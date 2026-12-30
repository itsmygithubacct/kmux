/* SPDX-License-Identifier: MIT */
#include "command.h"
#include "utf8.h"
#include <ctype.h>
#include <pwd.h>
#include <string.h>
#include <unistd.h>

/* The command language. Text becomes a tree of words first; then aliases are replaced and each
 * command is looked up. Both steps report errors at Source.line, so its value at every moment is
 * part of the behaviour: for example, a command followed by a comment counts as on the next line. */

enum { MAX_ASSIGNMENT=16384, MAX_NAME=1022, MAX_DEPTH=1000 };
typedef struct { const KmParseInput *in; unsigned line; bool no_alias; } Source;

typedef struct Tree Tree;
typedef struct { char *string; Tree *block; KmCommandList *commands; } Word; /* one of the three */
typedef struct { unsigned line; Word *words; size_t count,capacity; } Node;
struct Tree { Node *nodes; size_t count,capacity; };

typedef enum { END, BAD, NEWLINE, SEMICOLON, OPEN, CLOSE, HIDDEN, IF, ELIF, ELSE, ENDIF, FORMAT,
               TOKEN, ASSIGNMENT } Kind;
typedef struct {
    Source *source; const char *text; size_t length,offset;
    size_t escapes;        /* backslashes read but not yet returned */
    bool after_condition;  /* #{ here starts a format, not a comment */
    bool newline_pending;  /* the line number goes up when the next token is read */
    bool ended;
    bool have; Kind kind; char *value; /* the token looked at, if any */
    bool *scopes; size_t scope_count;  /* one for each open %if: is this branch taken? */
    unsigned depth;
    char *error;
} Parser;

static void free_tree(Tree *tree);
static void clear_node(Node *node) {
    for(size_t i=0;i<node->count;++i) {
        km_free(node->words[i].string);
        if(node->words[i].block) free_tree(node->words[i].block);
        if(node->words[i].commands) km_commands_free(node->words[i].commands);
    }
    km_free(node->words); *node=(Node){0};
}
static void clear_tree(Tree *tree) {
    for(size_t i=0;i<tree->count;++i) clear_node(&tree->nodes[i]);
    km_free(tree->nodes); *tree=(Tree){0};
}
static void free_tree(Tree *tree) { clear_tree(tree); km_free(tree); }
static void add_word(Node *node, Word word) {
    if(node->count==node->capacity) {
        node->capacity=node->capacity?node->capacity*2:4;
        node->words=km_realloc(node->words,node->capacity,sizeof(*node->words));
    }
    node->words[node->count++]=word;
}
static void add_node(Tree *tree, Node node) {
    if(tree->count==tree->capacity) {
        tree->capacity=tree->capacity?tree->capacity*2:4;
        tree->nodes=km_realloc(tree->nodes,tree->capacity,sizeof(*tree->nodes));
    }
    tree->nodes[tree->count++]=node;
}
static void move_nodes(Tree *to, Tree *from) {
    for(size_t i=0;i<from->count;++i) add_node(to,from->nodes[i]);
    km_free(from->nodes); *from=(Tree){0};
}

static char *located(const Source *source, const char *message) {
    return source->in->file?km_printf("%s:%u: %s",source->in->file,source->line,message):km_strdup(message);
}
/* Always false. The first error is the one that is reported. */
static bool fail(Parser *p, const char *message) {
    if(!p->error) p->error=located(p->source,message);
    return false;
}

/* Characters. EOF is -1. Backslash and newline join two lines, but only if the number of
 * backslashes is odd, so they have to be counted before the first one can be returned. */
static int get_raw(Parser *p) { return p->offset==p->length?-1:(unsigned char)p->text[p->offset++]; }
static void unget(Parser *p, int c) { if(p->offset && c!=-1) --p->offset; }
static int get(Parser *p) {
    if(p->escapes) { --p->escapes; return '\\'; }
    for(;;) {
        int c=get_raw(p);
        if(c=='\\') { ++p->escapes; continue; }
        if(c=='\n' && p->escapes%2) { ++p->source->line; --p->escapes; continue; }
        if(p->escapes) { unget(p,c); --p->escapes; return '\\'; }
        return c;
    }
}
/* Like strchr, a zero byte is in every set. */
static bool in_set(const char *set, int c) { return c!=-1 && strchr(set,c); }
static bool name_character(int c, bool first) {
    return c!=-1 && (isalpha(c) || c=='_' || (!first && isdigit(c)));
}

/* Like wctomb(), which has no limit at U+10FFFF. */
static bool add_character(KmBuf *out, uint32_t code) {
    char text[4];
    if(code>0x7fffffff || (code>=0xd800 && code<=0xdfff)) return false;
    if(code<0x110000) { km_buf_add(out,text,km_utf8_encode(code,text)); return true; }
    int more=code<0x200000?3:code<0x4000000?4:5;
    km_buf_add_byte(out,(uint8_t)(0xff00>>(more+1)|code>>more*6));
    while(more--) km_buf_add_byte(out,(uint8_t)(0x80|(code>>more*6&0x3f)));
    return true;
}
static bool read_escape(Parser *p, KmBuf *out) {
    static const char letters[]="abefsvrnt",meanings[]="\a\b\033\f \v\r\n\t";
    int c=get(p);
    if(c==-1) return false;
    if(c>='0' && c<='7') {
        int second=c<='3'?get(p):-1,third=second>='0' && second<='7'?get(p):-1;
        if(third<'0' || third>'7') return fail(p,"invalid octal escape");
        km_buf_add_byte(out,(uint8_t)((c-'0')*64+(second-'0')*8+third-'0'));
        return true;
    }
    if(c=='u' || c=='U') {
        const char *message=c=='u'?"invalid \\u argument":"invalid \\U argument";
        uint32_t code=0;
        for(int i=0;i<(c=='u'?4:8);++i) {
            int digit=get(p);
            if(digit==-1 || digit=='\n') return false;
            if(!isxdigit(digit)) return fail(p,message);
            code=code<<4|(uint32_t)(isdigit(digit)?digit-'0':tolower(digit)-'a'+10);
        }
        return add_character(out,code) || fail(p,message);
    }
    const char *letter=c?strchr(letters,c):NULL;
    km_buf_add_byte(out,(uint8_t)(letter?meanings[letter-letters]:c));
    return true;
}
static char *variable(const Source *source, const char *name) {
    return source->in->variable?source->in->variable(source->in->data,name):NULL;
}
static bool read_variable(Parser *p, KmBuf *out) {
    char name[MAX_NAME+1]; size_t n=0;
    int c=get(p);
    bool brackets=c=='{';
    if(c==-1) return false;
    if(!brackets) {
        if(!name_character(c,true)) { km_buf_add_byte(out,'$'); unget(p,c); return true; }
        name[n++]=(char)c;
    }
    for(;;) {
        c=get(p);
        if(brackets && c=='}') break;
        if(!name_character(c,false)) {
            if(brackets) return fail(p,"invalid environment variable");
            unget(p,c); break;
        }
        if(n==MAX_NAME) return fail(p,"environment variable is too long");
        name[n++]=(char)c;
    }
    name[n]=0;
    char *value=variable(p->source,name);
    if(value) km_buf_add_string(out,value);
    km_free(value);
    return true;
}
static bool read_tilde(Parser *p, KmBuf *out) {
    char name[MAX_NAME+1]; size_t n=0;
    for(;;) {
        int c=get(p);
        if(c==-1 || in_set("/ \t\n\"'",c)) { unget(p,c); break; }
        if(n==MAX_NAME) return fail(p,"user name is too long");
        name[n++]=(char)c;
    }
    name[n]=0;
    char *home=n?NULL:variable(p->source,"HOME");
    if(!home || !*home) {
        struct passwd *user=n?getpwnam(name):getpwuid(getuid());
        km_free(home); home=user?km_strdup(user->pw_dir):NULL;
    }
    if(!home) return false;
    km_buf_add_string(out,home); km_free(home);
    return true;
}
/* A word, starting with c. NULL if it is wrong. */
static char *read_word(Parser *p, int c) {
    KmBuf out={0};
    /* A tilde is special at the start and if the character before it was quoted differently. */
    enum { NOTHING=1 }; char quote=0,last=NOTHING;
    for(;;c=get(p)) {
again:
        if(c==-1) break;
        if(!quote && c=='\r') { c=get(p); if(c!='\n') { unget(p,c); c='\r'; } }
        if(!quote && in_set("\n \t;}",c) && c) break;
        if(c=='\n') {
            /* Inside quotes the indentation of the next line is dropped, and so is a comment. */
            ++p->source->line;
            km_buf_add_byte(&out,'\n');
            do c=get(p); while(c==' ' || c=='\t');
            if(c!='#') goto again;
            c=get(p);
            if(in_set(",#{}:",c)) { unget(p,c); c='#'; }
            else do c=get(p); while(c!='\n' && c!=-1);
            goto again;
        }
        if(c=='\'' && quote!='"') { quote=quote?0:'\''; continue; }
        if(c=='"' && quote!='\'') { quote=quote?0:'"'; continue; }
        bool special=quote!='\'',good=true;
        if(c=='\\' && special) good=read_escape(p,&out);
        else if(c=='~' && last!=quote && special) good=read_tilde(p,&out);
        else if(c=='$' && special) good=read_variable(p,&out);
        else km_buf_add_byte(&out,(uint8_t)c);
        if(!good) { km_buf_free(&out); return NULL; }
        last=quote;
    }
    unget(p,c);
    return km_buf_take(&out);
}
/* The rest of #{...}. It must end on the same line. */
static char *read_format(Parser *p) {
    KmBuf out={0};
    km_buf_add_string(&out,"#{");
    for(unsigned brackets=1;brackets;) {
        int c=get(p);
        if(c=='#') {
            km_buf_add_byte(&out,'#');
            c=get(p);
            if(c=='{') ++brackets;
        } else if(c=='}') --brackets;
        if(c==-1 || c=='\n') { km_buf_free(&out); return NULL; }
        km_buf_add_byte(&out,(uint8_t)c);
    }
    return km_buf_take(&out);
}
static Kind read_condition(Parser *p) {
    static const struct { const char *name; Kind kind; } names[]={
        {"%hidden",HIDDEN},{"%if",IF},{"%else",ELSE},{"%elif",ELIF},{"%endif",ENDIF}};
    KmBuf out={0};
    int c='%';
    do km_buf_add_byte(&out,(uint8_t)c); while((c=get(p))!=-1 && !in_set(" \t\n",c));
    unget(p,c);
    char *word=km_buf_take(&out);
    /* % and %1 are names, as in "bind %". */
    if(!word[strspn(word,"%0123456789")]) { p->value=word; return TOKEN; }
    p->after_condition=true;
    Kind kind=BAD;
    for(size_t i=0;i<KM_COUNT(names);++i) if(!strcmp(word,names[i].name)) kind=names[i].kind;
    km_free(word);
    return kind;
}
static bool is_assignment(const char *word) {
    if(!name_character((unsigned char)*word,true)) return false;
    while(name_character((unsigned char)*word,false)) ++word;
    return *word=='=';
}
static Kind read_token(Parser *p) {
    if(p->newline_pending) { ++p->source->line; p->newline_pending=false; }
    bool after_condition=p->after_condition;
    p->after_condition=false;
    for(;;) {
        int c=get(p);
        if(c==-1) {
            /* Every text ends with a newline, whether it is there or not. */
            if(p->ended) return END;
            p->ended=true; return NEWLINE;
        }
        if(c==' ' || c=='\t') continue;
        if(c=='\r') { c=get(p); if(c!='\n') { unget(p,c); c='\r'; } }
        switch(c) {
        case '\n': p->newline_pending=true; return NEWLINE;
        case ';': return SEMICOLON;
        case '{': return OPEN;
        case '}': return CLOSE;
        case '%': return read_condition(p);
        case '#':
            c=get(p);
            if(after_condition && c=='{') return (p->value=read_format(p))?FORMAT:BAD;
            while(c!='\n' && c!=-1) c=get(p);
            if(c==-1) continue;
            ++p->source->line; return NEWLINE;
        }
        if(!(p->value=read_word(p,c))) return BAD;
        return is_assignment(p->value)?ASSIGNMENT:TOKEN;
    }
}
/* Tokens are read as late as possible: an assignment must take effect before a later $NAME on the
 * same line is read, and the line number changes as they are read. */
static Kind peek(Parser *p) {
    if(!p->have) { km_free(p->value); p->value=NULL; p->kind=read_token(p); p->have=true; }
    return p->kind;
}
static void skip(Parser *p) { p->have=false; }
static char *take(Parser *p) { char *value=p->value; p->value=NULL; p->have=false; return value; }
static bool expect(Parser *p, Kind kind) {
    if(peek(p)!=kind) return fail(p,"syntax error");
    skip(p); return true;
}

static bool in_scope(const Parser *p) { return !p->scope_count || p->scopes[p->scope_count-1]; }
static bool assign(Parser *p, bool hidden) {
    const KmParseInput *in=p->source->in;
    if(peek(p)!=ASSIGNMENT) return fail(p,"syntax error");
    char *name=take(p),*equals=strchr(name,'=');
    bool good=strlen(name)<=MAX_ASSIGNMENT,wanted=!(in->flags&KM_PARSE_ONLY) && in->assign;
    for(size_t i=0;i<p->scope_count;++i) wanted=wanted && p->scopes[i];
    if(!good) fail(p,"environment variable is too long");
    else if(wanted) { *equals=0; in->assign(in->data,name,equals+1,hidden); }
    km_free(name);
    return good;
}

static bool parse_commands(Parser *p, Tree *out);
static bool parse_statement(Parser *p, Tree *out);

/* {...}: any number of lines. */
static bool parse_block(Parser *p, Tree *out) {
    skip(p);
    for(;;) {
        if(!parse_statement(p,out)) return false;
        if(peek(p)==CLOSE) { skip(p); return true; }
        if(!expect(p,NEWLINE)) return false;
    }
}
static bool parse_command(Parser *p, Node *out) {
    if(peek(p)==ASSIGNMENT) {
        if(!assign(p,false)) return false;
        if(peek(p)!=TOKEN) return true;
    }
    if(peek(p)!=TOKEN) return fail(p,"syntax error");
    add_word(out,(Word){.string=take(p)});
    for(;;) {
        Kind kind=peek(p);
        if(kind==TOKEN || kind==ASSIGNMENT) add_word(out,(Word){.string=take(p)});
        else if(kind==OPEN) {
            if(p->depth==MAX_DEPTH) return fail(p,"yacc stack overflow");
            Tree *block=km_alloc(sizeof(*block));
            add_word(out,(Word){.block=block});
            ++p->depth;
            if(!parse_block(p,block)) return false;
            --p->depth;
        } else break;
    }
    out->line=p->source->line;
    return true;
}
/* The condition of %if or %elif. */
static bool read_flag(Parser *p, bool *flag) {
    const KmParseInput *in=p->source->in;
    skip(p);
    if(peek(p)!=FORMAT && peek(p)!=TOKEN) return fail(p,"syntax error");
    char *text=take(p),*value=in->expand?in->expand(in->data,text):NULL;
    if(value) { km_free(text); text=value; }
    *flag=*text && strcmp(text,"0");
    km_free(text);
    return true;
}
/* One branch: the rest of this line, or whole lines if %if was alone on its line. */
static bool parse_branch(Parser *p, bool lines, Tree *out) {
    if(!lines) return parse_commands(p,out);
    if(!expect(p,NEWLINE)) return false;
    do {
        if(!parse_statement(p,out) || !expect(p,NEWLINE)) return false;
    } while(peek(p)!=ELIF && peek(p)!=ELSE && peek(p)!=ENDIF && peek(p)!=END);
    return true;
}
/* *lines says on entry whether the form with several lines is allowed, and afterwards whether it
 * was used. */
static bool parse_if(Parser *p, bool *lines, Tree *out) {
    bool flag,taken=false,last=false,good=false;
    Tree branch={0};
    if(p->depth==MAX_DEPTH) return fail(p,"yacc stack overflow");
    if(!read_flag(p,&flag)) return false;
    ++p->depth;
    p->scopes=km_realloc(p->scopes,p->scope_count+1,sizeof(*p->scopes));
    size_t scope=p->scope_count++;
    p->scopes[scope]=flag;
    *lines=*lines && peek(p)==NEWLINE;
    for(;;) {
        if(!parse_branch(p,*lines,&branch)) break;
        if(flag && !taken) { taken=true; move_nodes(out,&branch); } else clear_tree(&branch);
        Kind kind=peek(p);
        if(kind==ENDIF) { skip(p); good=true; break; }
        if(last || (kind!=ELIF && kind!=ELSE)) { fail(p,"syntax error"); break; }
        if(kind==ELSE) {
            /* Only the branch before this one counts for assignments inside %else, but all of them
             * for commands. This is what tmux does. */
            skip(p); last=true; flag=true;
            p->scopes[scope]=!p->scopes[scope];
        } else {
            if(!read_flag(p,&flag)) break;
            p->scopes[scope]=flag;
        }
    }
    clear_tree(&branch);
    p->scope_count=scope; --p->depth;
    return good;
}
/* What follows the first command or condition of a line. */
static bool parse_more(Parser *p, Tree *out) {
    while(peek(p)==SEMICOLON) {
        skip(p);
        if(peek(p)==IF) {
            bool lines=false;
            if(!parse_if(p,&lines,out)) return false;
        } else if(peek(p)==TOKEN || peek(p)==ASSIGNMENT) {
            Node node={0};
            if(!parse_command(p,&node)) { clear_node(&node); return false; }
            /* An assignment on its own drops the commands before it. This is what tmux does. */
            if(node.count && in_scope(p)) add_node(out,node);
            else { clear_node(&node); clear_tree(out); }
        }
    }
    return true;
}
static bool parse_commands(Parser *p, Tree *out) {
    if(peek(p)==IF) {
        bool lines=false;
        if(!parse_if(p,&lines,out)) return false;
    } else {
        Node node={0};
        if(!parse_command(p,&node)) { clear_node(&node); return false; }
        if(node.count && in_scope(p)) add_node(out,node); else clear_node(&node);
    }
    return parse_more(p,out);
}
/* What can stand on a line of its own, or nothing. Adds to out. */
static bool parse_statement(Parser *p, Tree *out) {
    Tree tree={0};
    bool good=true,lines=true;
    switch(peek(p)) {
    case HIDDEN: skip(p); return assign(p,true);
    case IF: good=parse_if(p,&lines,&tree) && (lines || parse_more(p,&tree)); break;
    case TOKEN: case ASSIGNMENT: good=parse_commands(p,&tree); break;
    default: return true;
    }
    if(good && in_scope(p)) move_nodes(out,&tree); else clear_tree(&tree);
    return good;
}
static bool parse_tree(Source *source, const char *text, size_t length, Tree *out, char **error) {
    Parser p={.source=source,.text=text,.length=length};
    bool good=true;
    while(good && peek(&p)!=END) good=parse_statement(&p,out) && expect(&p,NEWLINE);
    if(!good) { clear_tree(out); *error=p.error?p.error:located(source,"syntax error"); }
    else km_free(p.error);
    km_free(p.value); km_free(p.scopes);
    return good;
}

static KmCommandList *build(Tree *tree, Source *source, char **error);

/* Returns true if the command was an alias; *out is then what it stands for, or NULL if that is wrong. */
static bool build_alias(Node *node, Source *source, KmCommandList **out, char **error) {
    const KmParseInput *in=source->in;
    if(source->no_alias) return false;
    if(!node->count || !node->words[0].string) { *out=km_commands_new(); return true; }
    char *alias=in->alias?in->alias(in->data,node->words[0].string):NULL;
    if(!alias) return false;
    Tree tree={0};
    *out=NULL;
    if(parse_tree(source,alias,strlen(alias),&tree,error)) {
        if(tree.count) {
            for(size_t i=1;i<node->count;++i) {
                add_word(&tree.nodes[tree.count-1],node->words[i]);
                node->words[i]=(Word){0};
            }
        }
        source->no_alias=true;
        *out=build(&tree,source,error);
        source->no_alias=false;
        clear_tree(&tree);
    }
    km_free(alias);
    return true;
}
static KmCommandList *build_command(Node *node, Source *source, char **error) {
    KmCommandList *out;
    if(build_alias(node,source,&out,error)) return out;
    KmArg *values=km_alloc((node->count+1)*sizeof(*values));
    for(size_t i=0;i<node->count;++i) {
        Word *word=&node->words[i];
        if(word->block && !(word->commands=build(word->block,source,error))) {
            for(size_t j=0;j<i;++j) { km_free(values[j].string); if(values[j].commands) km_commands_free(values[j].commands); }
            km_free(values);
            return NULL;
        }
        values[i]=(KmArg){.string=word->string,.commands=word->commands};
        word->string=NULL; word->commands=NULL;
    }
    char *problem;
    KmCommand *command=km_command_new(values,(unsigned)node->count,source->in->file,source->line,&problem);
    km_free(values);
    if(!command) { *error=located(source,problem); km_free(problem); return NULL; }
    command->verbose=source->in->flags&KM_PARSE_VERBOSE;
    out=km_commands_new();
    km_commands_append(out,command);
    return out;
}
static void finish_group(KmCommandList *out, KmCommandList *group, const Source *source) {
    const KmParseInput *in=source->in;
    if(!group) return;
    if((in->flags&KM_PARSE_VERBOSE) && in->print) {
        char *commands=km_commands_print(group,false);
        char *text=in->file?km_printf("%s:%u: %s",in->file,source->line,commands)
                           :km_printf("%u: %s",source->line,commands);
        in->print(in->data,text);
        km_free(commands); km_free(text);
    }
    km_commands_join(out,group); km_commands_free(group);
}
static KmCommandList *build(Tree *tree, Source *source, char **error) {
    KmCommandList *out=km_commands_new(),*group=NULL;
    unsigned line=0;
    for(size_t i=0;i<tree->count;++i) {
        Node *node=&tree->nodes[i];
        /* A failing command stops only the rest of its line. */
        if(group && !(source->in->flags&KM_PARSE_ONE_GROUP) && node->line!=line) {
            finish_group(out,group,source); group=NULL;
        }
        if(!group) group=km_commands_new();
        line=source->line=node->line;
        KmCommandList *commands=build_command(node,source,error);
        if(!commands) { km_commands_free(out); km_commands_free(group); return NULL; }
        km_commands_join_group(group,commands); km_commands_free(commands);
    }
    finish_group(out,group,source);
    return out;
}

KmCommandList *km_parse_text(const char *text, size_t length, const KmParseInput *in, char **error) {
    Source source={.in=in,.line=in->line,.no_alias=in->flags&KM_PARSE_NO_ALIAS};
    Tree tree={0};
    KmCommandList *out=NULL;
    *error=NULL;
    if(parse_tree(&source,text,length,&tree,error)) out=build(&tree,&source,error);
    clear_tree(&tree);
    return out;
}
KmCommandList *km_parse_arguments(KmArg *values, unsigned count, const KmParseInput *in, char **error) {
    Source source={.in=in,.line=in->line,.no_alias=in->flags&KM_PARSE_NO_ALIAS};
    Tree tree={0};
    Node node={.line=in->line};
    *error=NULL;
    for(unsigned i=0;i<count;++i) {
        if(values[i].commands) { add_word(&node,(Word){.commands=km_commands_ref(values[i].commands)}); continue; }
        char *word=km_strdup(values[i].string);
        size_t n=strlen(word);
        bool end=false;
        if(n && word[n-1]==';') {
            word[--n]=0;
            if(n && word[n-1]=='\\') word[n-1]=';'; else end=true;
        }
        if(!end || n) add_word(&node,(Word){.string=word}); else km_free(word);
        if(end) { add_node(&tree,node); node=(Node){.line=in->line}; }
    }
    if(node.count) add_node(&tree,node);
    KmCommandList *out=build(&tree,&source,error);
    clear_tree(&tree);
    return out;
}

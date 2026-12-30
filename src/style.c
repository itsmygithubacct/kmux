/* SPDX-License-Identifier: MIT */
#include "style.h"
#include "colour.h"
#include "links.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* The addresses of #[link=...]. A style is copied often, so it has only the number. */
static KmLinks *links;

/* What the style has when nothing is said about it. */
static const KmStyle unset={.fill=KM_COLOUR_DEFAULT,.width=-1,.pad=-1};

void km_style_from_cell(KmStyle *style, const KmCell *cell) { *style=unset; style->cell=*cell; }

typedef struct { const char *name; int value; } Name;
static int find(const Name *names, size_t count, const char *text) {
    for(size_t i=0;i<count;++i) if(!strcasecmp(names[i].name,text)) return names[i].value;
    return -1;
}
static const Name lists[]={{"on",KM_LIST_ON},{"focus",KM_LIST_FOCUS},{"left-marker",KM_LIST_LEFT_MARKER},
                           {"right-marker",KM_LIST_RIGHT_MARKER}},
    aligns[]={{"left",KM_ALIGN_LEFT},{"centre",KM_ALIGN_CENTRE},{"right",KM_ALIGN_RIGHT},
              {"absolute-centre",KM_ALIGN_ABSOLUTE_CENTRE}},
    ranges[]={{"left",KM_RANGE_LEFT},{"right",KM_RANGE_RIGHT},{"control",KM_RANGE_CONTROL},{"pane",KM_RANGE_PANE},
              {"window",KM_RANGE_WINDOW},{"session",KM_RANGE_SESSION},{"user",KM_RANGE_USER}},
    defaults[]={{"push-default",KM_STYLE_DEFAULT_PUSH},{"pop-default",KM_STYLE_DEFAULT_POP},
                {"set-default",KM_STYLE_DEFAULT_SET}};
static const char *name_of(const Name *names, size_t count, int value) {
    for(size_t i=0;i<count;++i) if(names[i].value==value) return names[i].name;
    return "";
}

static bool number(const char *text, int64_t high, unsigned *out) {
    int64_t n; const char *why;
    if(!km_number(text,0,high,&n,&why)) return false;
    *out=(unsigned)n;
    return true;
}
static bool colour(const char *text, int32_t other, int32_t *out) {
    int32_t value=km_colour_parse(text);
    if(value==KM_COLOUR_NONE) return false;
    *out=value==KM_COLOUR_DEFAULT?other:value;
    return true;
}
/* text is what follows "range=", such as "window|3". */
static bool parse_range(KmStyle *style, char *text) {
    char *argument=strchr(text,'|'); unsigned n=0;
    if(argument) { *argument++=0; if(!*argument) return false; }
    int type=find(ranges,KM_COUNT(ranges),text);
    switch(type) {
        case KM_RANGE_LEFT: case KM_RANGE_RIGHT: if(argument) return false; break;
        case KM_RANGE_CONTROL: if(!argument || !number(argument,9,&n)) return false; break;
        case KM_RANGE_PANE: if(!argument || *argument!='%' || !number(argument+1,UINT32_MAX,&n)) return false; break;
        case KM_RANGE_WINDOW: if(!argument || !number(argument,UINT32_MAX,&n)) return false; break;
        case KM_RANGE_SESSION: if(!argument || *argument!='$' || !number(argument+1,UINT32_MAX,&n)) return false; break;
        case KM_RANGE_USER: if(!argument) return false; break;
        default: return true; /* tmux ignores other names */
    }
    style->range=(KmRangeType)type; style->range_argument=n;
    snprintf(style->range_string,sizeof style->range_string,"%s",type==KM_RANGE_USER?argument:"");
    return true;
}
/* One word, which may be changed. */
static bool parse_word(KmStyle *style, const KmCell *base, char *word) {
    size_t n=strlen(word); KmCell *cell=&style->cell; int value; unsigned count;
#define HAS(prefix) (n>sizeof(prefix)-1 && !strncasecmp(word,prefix,sizeof(prefix)-1))
    if(!strcasecmp(word,"default")) {
        cell->fg=base->fg; cell->bg=base->bg; cell->us=base->us;
        cell->attr=base->attr; cell->flags=base->flags; style->link=0;
    } else if(!strcasecmp(word,"ignore")) style->ignore=true;
    else if(!strcasecmp(word,"noignore")) style->ignore=false;
    else if((value=find(defaults,KM_COUNT(defaults),word))!=-1) style->default_type=value;
    else if(!strcasecmp(word,"nolist")) style->list=KM_LIST_OFF;
    else if(!strncasecmp(word,"list=",5)) {
        if((value=find(lists,KM_COUNT(lists),word+5))==-1) return false;
        style->list=(KmListPart)value;
    } else if(!strcasecmp(word,"norange")) {
        style->range=KM_RANGE_NONE; style->range_argument=0; *style->range_string=0;
    } else if(HAS("range=")) return parse_range(style,word+6);
    else if(!strcasecmp(word,"noalign")) style->align=KM_ALIGN_DEFAULT;
    else if(HAS("align=")) {
        if((value=find(aligns,KM_COUNT(aligns),word+6))==-1) return false;
        style->align=(KmAlign)value;
    } else if(HAS("fill=")) return colour(word+5,KM_COLOUR_DEFAULT,&style->fill);
    else if(HAS("dim=")) {
        if(word[n-1]=='%') word[n-1]=0;
        if(!number(word+4,100,&count)) return false;
        style->dim=(int)count;
    } else if(HAS("fg=")) return colour(word+3,base->fg,&cell->fg);
    else if(HAS("bg=")) return colour(word+3,base->bg,&cell->bg);
    else if(n>3 && !strncasecmp(word+1,"g=",2)) return false;
    else if(HAS("us=")) return colour(word+3,base->us,&cell->us);
    else if(!strcasecmp(word,"none")) cell->attr=0;
    else if(HAS("no")) {
        if(!strcmp(word+2,"link")) style->link=0;
        else if(!strcmp(word+2,"attr")) cell->attr|=KM_ATTR_NOATTR;
        else {
            if((value=km_attributes_parse(word+2))==-1) return false;
            cell->attr&=(uint16_t)~value;
        }
    } else if(HAS("width=")) {
        bool percent=n>7 && word[n-1]=='%';
        if(percent) word[n-1]=0;
        if(!number(word+6,percent?100:UINT32_MAX,&count)) return false;
        style->width=(int)count; style->width_percent=percent;
    } else if(HAS("pad=")) {
        if(!number(word+4,UINT32_MAX,&count)) return false;
        style->pad=(int)count;
    } else if(!strncasecmp(word,"link=",5)) {
        if(!links && word[5]) links=km_links_new();
        style->link=word[5]?km_links_put(links,word+5,word+5):0;
    } else {
        if((value=km_attributes_parse(word))==-1) return false;
        cell->attr|=(uint16_t)value;
    }
#undef HAS
    return true;
}
bool km_style_parse(KmStyle *style, const KmCell *base, const char *text) {
    static const char separators[]=" ,\n";
    /* base may be the cell of this style, which changes on the way. */
    const KmCell from=*base; const KmCell *use=base==&style->cell?base:&from; KmStyle saved=*style;
    for(;;) {
        char word[256]; size_t n;
        text+=strspn(text,separators);
        if(!*text) return true;
        n=strcspn(text,separators);
        if(n>=sizeof word) break;
        memcpy(word,text,n); word[n]=0; text+=n;
        if(!parse_word(style,use,word)) break;
    }
    *style=saved;
    return false;
}
bool km_style_parse_colour(KmStyle *style, const KmCell *base, const char *text) {
    km_style_from_cell(style,base);
    if(!*text) { style->cell.fg=KM_COLOUR_NONE; return true; }
    return colour(text,base->fg,&style->cell.fg);
}

const char *km_style_link(const KmStyle *style) {
    const char *uri;
    return style->link && links && km_links_get(links,style->link,&uri,NULL,NULL)?uri:NULL;
}
void km_style_add_to(const KmStyle *style, KmCell *cell) {
    if(style->cell.fg!=KM_COLOUR_DEFAULT) cell->fg=style->cell.fg;
    if(style->cell.bg!=KM_COLOUR_DEFAULT) cell->bg=style->cell.bg;
    if(style->cell.us!=KM_COLOUR_DEFAULT) cell->us=style->cell.us;
    cell->attr|=style->cell.attr;
}

static void KM_PRINTF(2,3) append(KmBuf *out, const char *format, ...) {
    va_list values;
    if(km_buf_length(out)) km_buf_add_byte(out,',');
    va_start(values,format);
    char *text=km_vprintf(format,values);
    va_end(values);
    km_buf_add_string(out,text); km_free(text);
}
const char *km_style_print(const KmStyle *style) {
    static char result[2048]; const KmCell *cell=&style->cell; const char *uri=km_style_link(style); KmBuf out={0};
    if(style->list) append(&out,"list=%s",name_of(lists,KM_COUNT(lists),style->list));
    if(style->range) {
        const char *name=name_of(ranges,KM_COUNT(ranges),style->range);
        switch(style->range) {
            case KM_RANGE_PANE: append(&out,"range=%s|%%%u",name,style->range_argument); break;
            case KM_RANGE_SESSION: append(&out,"range=%s|$%u",name,style->range_argument); break;
            case KM_RANGE_WINDOW: case KM_RANGE_CONTROL: append(&out,"range=%s|%u",name,style->range_argument); break;
            case KM_RANGE_USER: append(&out,"range=%s|%s",name,style->range_string); break;
            default: append(&out,"range=%s",name);
        }
    }
    if(style->align) append(&out,"align=%s",name_of(aligns,KM_COUNT(aligns),style->align));
    if(style->default_type) append(&out,"%s",name_of(defaults,KM_COUNT(defaults),style->default_type));
    if(style->fill!=KM_COLOUR_DEFAULT) append(&out,"fill=%s",km_colour_name(style->fill));
    if(style->dim) append(&out,"dim=%d%%",style->dim);
    if(cell->fg!=KM_COLOUR_DEFAULT) append(&out,"fg=%s",km_colour_name(cell->fg));
    if(cell->bg!=KM_COLOUR_DEFAULT) append(&out,"bg=%s",km_colour_name(cell->bg));
    if(cell->us!=KM_COLOUR_DEFAULT) append(&out,"us=%s",km_colour_name(cell->us));
    if(cell->attr) append(&out,"%s",km_attributes_name(cell->attr));
    if(style->width>=0) append(&out,style->width_percent?"width=%d%%":"width=%d",style->width);
    if(style->pad>=0) append(&out,"pad=%d",style->pad);
    if(uri) append(&out,"link=%s",uri);
    snprintf(result,sizeof result,"%s",km_buf_length(&out)?km_buf_string(&out):"default");
    km_buf_free(&out);
    return result;
}

const KmStyleRange *km_style_range_at(const KmStyleRanges *ranges_, unsigned x) {
    for(size_t i=0;ranges_ && i<ranges_->count;++i)
        if(x>=ranges_->items[i].start && x<ranges_->items[i].end) return &ranges_->items[i];
    return NULL;
}
void km_style_ranges_free(KmStyleRanges *ranges_) { km_free(ranges_->items); *ranges_=(KmStyleRanges){0}; }

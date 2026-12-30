/* SPDX-License-Identifier: ISC */
/* The filters of find-window are those of cmd-find-window.c in tmux 3.8a:
 *
 * Copyright (c) 2009 Nicholas Marriott <nicholas.marriott@gmail.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
#include "choose.h"
#include "buffers.h"
#include "cmd.h"
#include <string.h>

/* choose-tree, choose-client, choose-buffer, customize-mode, switch-mode and find-window. */

char *km_choose_text(const KmArgs *args, char flag, const char *otherwise) { const char *text=args?km_args_get(args,flag):NULL; return km_strdup(text?text:otherwise); }
KmKey km_choose_key(KmFormat *f, const char *format, unsigned line) {
    km_format_add(f,"line","%u",line);
    char *text=km_format_expand(f,format); KmKey key=km_key_parse(text);
    km_free(text); km_format_free(f); return key;
}

KmResult km_cmd_choose(KmCommand *command, KmItem *item) {
    static const struct { const char *name; const KmMode *mode; } modes[]={{"choose-tree",&km_choose_tree_mode},{"choose-client",&km_choose_client_mode},
        {"choose-buffer",&km_choose_buffer_mode},{"customize-mode",&km_customize_mode},{"switch-mode",&km_switcher_mode}};
    const char *name=command->entry->name; const KmMode *mode=NULL; KmSort sort;
    if(!km_sort_args(item,command->args,&sort)) return KM_FAILED;
    for(size_t i=0;i<KM_COUNT(modes);++i) if(!strcmp(name,modes[i].name)) mode=modes[i].mode;
    if(mode==&km_choose_buffer_mode && !km_buffers_count()) return KM_DONE;
    if(mode==&km_choose_client_mode) {
        KmList clients=km_sorted_clients(NULL); bool none=!clients.count; km_list_free(&clients);
        if(none) return KM_DONE;
    }
    km_mode_open(item->target.pane,mode,item,&item->target,command->args);
    return KM_DONE;
}

KmResult km_cmd_find_window(KmCommand *command, KmItem *item) {
    const KmArgs *args=command->args; const char *text=km_args_string(args,0); char *error=NULL;
    bool regex=km_args_has(args,'r'),any_case=km_args_has(args,'i'),content=km_args_has(args,'C'),name=km_args_has(args,'N'),title=km_args_has(args,'T');
    const char *how=regex && any_case?"/ri":regex?"/r":any_case?"/i":"",*star=regex?"":"*";
    if(!content && !name && !title) content=name=title=true;
    char *parts[3]; size_t count=0;
    if(content) parts[count++]=km_printf("#{C%s:%s}",how,text);
    if(name) parts[count++]=km_printf("#{m%s:%s%s%s,#{window_name}}",how,star,text,star);
    if(title) parts[count++]=km_printf("#{m%s:%s%s%s,#{pane_title}}",how,star,text,star);
    char *filter=parts[--count];
    while(count) { char *both=km_printf("#{||:%s,%s}",parts[--count],filter); km_free(parts[count]); km_free(filter); filter=both; }
    static const KmArgSpec spec={"f:Z",0,0,NULL}; KmArg words[4]; unsigned used=0;
    words[used++]=(KmArg){.string=km_strdup("choose-tree")}; words[used++]=(KmArg){.string=km_strdup("-f")}; words[used++]=(KmArg){.string=filter};
    if(km_args_has(args,'Z')) words[used++]=(KmArg){.string=km_strdup("-Z")};
    KmArgs *own=km_args_parse(&spec,words,used,&error);
    if(!own) { km_item_error(item,"%s",error); km_free(error); return KM_FAILED; }
    km_mode_open(item->target.pane,&km_choose_tree_mode,item,&item->target,own); km_args_free(own);
    return KM_DONE;
}

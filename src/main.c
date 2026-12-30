/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "front.h"
#include "model.h"
#include <errno.h>
#include <locale.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

static _Noreturn void usage(int status) {
    fprintf(status?stderr:stdout,"usage: kmux [-2CDhlNuVv] [-c shell-command] [-f file] [-L socket-name]\n"
        "            [-S socket-path] [-T features] [command [flags]]\n");
    exit(status);
}
static bool utf8_locale(void) {
    /* kmux itself is a UTF-8 terminal, so inside one it is safe to assume. */
    if(getenv("TMUX")) return true;
    const char *names[]={"LC_ALL","LC_CTYPE","LANG"},*value="";
    for(size_t i=0;i<KM_COUNT(names) && !*value;++i) if((value=getenv(names[i]))==NULL) value="";
    return strcasestr(value,"UTF-8") || strcasestr(value,"UTF8");
}
static void add_default_configs(void) {
    static const char *const places[]={"/etc/kmux.conf","~/.kmux.conf","$XDG_CONFIG_HOME/kmux/kmux.conf",
                                       "~/.config/kmux/kmux.conf"};
    const char *home=getenv("HOME"),*xdg=getenv("XDG_CONFIG_HOME");
    if(!home || !*home) { struct passwd *pw=getpwuid(getuid()); home=pw?pw->pw_dir:""; }
    for(size_t i=0;i<KM_COUNT(places);++i) {
        const char *p=places[i]; char *full;
        if(*p=='~') full=km_printf("%s%s",home,p+1);
        else if(*p=='$') { if(!xdg || !*xdg) continue; full=km_printf("%s%s",xdg,strchr(p,'/')); }
        else full=km_strdup(p);
        bool seen=false;
        for(size_t j=0;j<km_server.config_files.count;++j) seen=seen || !strcmp(km_server.config_files.items[j],full);
        if(seen) km_free(full); else km_strings_take(&km_server.config_files,full);
    }
}
int main(int argc, char **argv) {
    if(!setlocale(LC_CTYPE,"en_US.UTF-8")) setlocale(LC_CTYPE,"C.UTF-8");
    setlocale(LC_TIME,""); tzset();
    unsigned flags=**argv=='-'?KM_CLIENT_LOGIN:0; int option,verbose=0; bool own_config=false;
    char *path=NULL,*label=NULL,*features=km_strdup(""); const char *shell_command=NULL;
    while((option=getopt(argc,argv,"+:2c:CDdf:hlL:NqS:T:uUvV"))!=-1) switch(option) {
        case '2': case 'T': {
            char *more=km_printf("%s%s%s",features,*features?",":"",option=='2'?"256":optarg);
            km_free(features); features=more; break; }
        case 'c': shell_command=optarg; break;
        case 'C': flags|=flags&KM_CLIENT_CONTROL?KM_CLIENT_CONTROL_QUIET:KM_CLIENT_CONTROL; break;
        case 'D': flags|=KM_CLIENT_NO_FORK; break;
        case 'f': if(!own_config) km_server.config_required=own_config=true;
            km_strings_add(&km_server.config_files,optarg); break;
        case 'h': usage(0);
        /* Plugins cut the number out of "tmux 3.8a", so that part stays the same. */
        case 'V': printf("tmux %s compatible (kmux %s)\n",KMUX_TMUX_VERSION,KMUX_VERSION); return 0;
        case 'l': flags|=KM_CLIENT_LOGIN; break;
        case 'L': km_free(label); label=km_strdup(optarg); break;
        case 'N': flags|=KM_CLIENT_NO_START; break;
        case 'q': break;
        case 'S': km_free(path); path=km_strdup(optarg); break;
        case 'u': flags|=KM_CLIENT_UTF8; break;
        case 'v': ++verbose; break;
        /* The words of the getopt() in tmux, whatever libc this is. */
        case ':': fprintf(stderr,"kmux: option requires an argument -- %c\n",optopt); usage(1);
        default: fprintf(stderr,"kmux: unknown option -- %c\n",optopt); usage(1);
    }
    argc-=optind; argv+=optind;
    if(argc && (shell_command || flags&KM_CLIENT_NO_FORK)) usage(1);
    if(utf8_locale()) flags|=KM_CLIENT_UTF8;
    if(!own_config) add_default_configs();
    km_server.log_level=verbose; km_log_open("client",verbose);
    if(shell_command) {
        const char *shell=getenv("SHELL"); if(!shell || *shell!='/') shell="/bin/sh";
        execl(shell,shell,"-c",shell_command,(char *)NULL);
        fprintf(stderr,"exec failed: %s\n",strerror(errno)); return 1;
    }
    /* -S or -L, then the server this shell runs in, then the default one. */
    const char *inside=getenv("TMUX");
    if(!path && !label && inside && *inside && *inside!=',') path=km_strndup(inside,strcspn(inside,","));
    if(!path) {
        char *error; path=km_socket_path(label?label:"default",&error);
        if(!path) { fprintf(stderr,"%s\n",error); return 1; }
        flags|=KM_CLIENT_DEFAULT_SOCKET;
    }
    return km_front_run(argc,argv,flags,features,path);
}

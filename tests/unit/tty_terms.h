/* SPDX-License-Identifier: MIT */
#ifndef KMUX_TTY_TERMS_H
#define KMUX_TTY_TERMS_H
/* Terminal descriptions for the tests, as the client would send them. */
#define TERM_MOVES "cup=\033[%i%p1%d;%p2%dH","clear=\033[H\033[2J","home=\033[H","cub1=\b","cud1=\n","cuf1=\033[C","cuu1=\033[A","bel=\a"
#define TERM_MOVES_N "cub=\033[%p1%dD","cud=\033[%p1%dB","cuf=\033[%p1%dC","cuu=\033[%p1%dA","hpa=\033[%i%p1%dG","vpa=\033[%i%p1%dd"
#define TERM_ERASE "el=\033[K","ed=\033[J"
#define TERM_SCROLL "csr=\033[%i%p1%d;%p2%dr","ind=\n","ri=\033M"
#define TERM_STYLE "sgr0=\033(B\033[m","bold=\033[1m","dim=\033[2m","sitm=\033[3m","smul=\033[4m","blink=\033[5m","rev=\033[7m","invis=\033[8m","smso=\033[7m"
#define TERM_ACS "smacs=\033(0","rmacs=\033(B","acsc=``aaffggjjkkllmmnnooppqqrrssttuuvvwwxxyyzz{{||}}~~"
#define TERM_256 "colors=256","setaf=\033[%?%p1%{8}%<%t3%p1%d%e%p1%{16}%<%t9%p1%{8}%-%d%e38;5;%p1%d%;m",\
                 "setab=\033[%?%p1%{8}%<%t4%p1%d%e%p1%{16}%<%t10%p1%{8}%-%d%e48;5;%p1%d%;m"
#define TERM_8 "colors=8","setaf=\033[3%p1%dm","setab=\033[4%p1%dm"
#define TERM_CURSOR "civis=\033[?25l","cnorm=\033[?12l\033[?25h","cvvis=\033[?12;25h","smcup=\033[?1049h","rmcup=\033[?1049l","smkx=\033[?1h\033=","rmkx=\033[?1l\033>"

static const char *const xterm_caps[]={"am=1","xenl=1","bce=1","AX=1","XT=1",TERM_MOVES,TERM_MOVES_N,TERM_ERASE,TERM_SCROLL,TERM_STYLE,TERM_ACS,TERM_256,
    TERM_CURSOR,"indn=\033[%p1%dS","rin=\033[%p1%dT","ech=\033[%p1%dX","rep=%p1%c\033[%p2%{1}%-%db","kmous=\033[<","kf1=\033OP","kf5=\033[15~","kf13=\033[1;2P",
    "kcuu1=\033OA","kbs=\177","khome=\033OH","kcbt=\033[Z",NULL};
/* Kitty has no bce in its terminfo entry. */
static const char *const kitty_caps[]={"am=1","xenl=1","bce=0","Tc=1",TERM_MOVES,TERM_MOVES_N,TERM_ERASE,TERM_SCROLL,TERM_STYLE,TERM_ACS,TERM_256,
    TERM_CURSOR,"indn=\033[%p1%dS","rin=\033[%p1%dT","ech=\033[%p1%dX","rep=%p1%c\033[%p2%{1}%-%db","kmous=\033[M","smxx=\033[9m",
    "Smulx=\033[4:%p1%dm","Setulc=\033[58:2:%p1%{65536}%/%d:%p1%{256}%/%{255}%&%d:%p1%{255}%&%d%;m","kcbt=\033[Z","kbs=\177",NULL};
static const char *const linux_caps[]={"am=1","xenl=1","bce=1","ncv=18",TERM_MOVES,TERM_MOVES_N,TERM_ERASE,TERM_SCROLL,TERM_STYLE,TERM_ACS,TERM_8,
    TERM_CURSOR,"ech=\033[%p1%dX",NULL};
static const char *const vt100_caps[]={"am=1","xenl=1",TERM_MOVES,TERM_ERASE,TERM_SCROLL,"sgr0=\033[m\017","bold=\033[1m","rev=\033[7m","smul=\033[4m",
    "smacs=\016","rmacs=\017","acsc=``aaffggjjkkllmmnnooppqqrrssttuuvvwwxxyyzz{{||}}~~",NULL};
/* No automatic margin; an automatic margin that wraps at once; and hardly anything at all. */
static const char *const no_am_caps[]={"bce=1","AX=1","XT=1",TERM_MOVES,TERM_MOVES_N,TERM_ERASE,TERM_SCROLL,TERM_STYLE,TERM_ACS,TERM_256,TERM_CURSOR,"ech=\033[%p1%dX",NULL};
static const char *const no_xenl_caps[]={"am=1",TERM_MOVES,TERM_ERASE,TERM_SCROLL,TERM_STYLE,TERM_8,NULL};
static const char *const bare_caps[]={"am=1","cup=\033[%i%p1%d;%p2%dH","clear=\033[H\033[2J",NULL};
#endif

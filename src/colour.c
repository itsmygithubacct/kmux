/* SPDX-License-Identifier: MIT */
#include "colour.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "colour_table.h"

static const char *const basic_names[]={"black","red","green","yellow","blue","magenta","cyan","white"};
static const struct { const char *name,*option; int terminal; } themes[KM_THEME_COLOURS]={
    {"themeblack","black",0},{"themewhite","white",7},{"themelightgrey","light-grey",7},
    {"themedarkgrey","dark-grey",0},{"themegreen","green",2},{"themeyellow","yellow",3},
    {"themered","red",1},{"themeblue","blue",4},{"themecyan","cyan",6},{"thememagenta","magenta",5},
};
const char *km_colour_theme_option(unsigned n, bool light) {
    static char name[40];
    if(n>=KM_THEME_COLOURS) return NULL;
    snprintf(name,sizeof(name),"%s-theme-%s",light?"light":"dark",themes[n].option);
    return name;
}
int32_t km_colour_theme_terminal(unsigned n) {
    return n<KM_THEME_COLOURS?themes[n].terminal:KM_COLOUR_DEFAULT;
}
const char *km_colour_name(int32_t c) {
    static char text[32];
    if(c==KM_COLOUR_NONE) return "none";
    if(c&KM_COLOUR_THEME) return (c&0xFF)<KM_THEME_COLOURS?themes[c&0xFF].name:"invalid";
    if(c&KM_COLOUR_RGB) { snprintf(text,sizeof(text),"#%06x",(unsigned)c&0xFFFFFF); return text; }
    if(c&KM_COLOUR_256) { snprintf(text,sizeof(text),"colour%u",(unsigned)c&0xFF); return text; }
    if(c>=0 && c<8) return basic_names[c];
    if(c>=90 && c<98) { snprintf(text,sizeof(text),"bright%s",basic_names[c-90]); return text; }
    return c==KM_COLOUR_DEFAULT?"default":c==KM_COLOUR_TERMINAL?"terminal":"invalid";
}
static int32_t by_name(const char *name) {
    if(!strncasecmp(name,"grey",4) || !strncasecmp(name,"gray",4)) {
        int64_t percent;
        if(!name[4]) return KM_RGB(0xBE,0xBE,0xBE);
        if(!km_number(name+4,0,100,&percent,NULL)) return KM_COLOUR_NONE;
        int level=(int)round(2.55*(double)percent);
        return KM_RGB(level,level,level);
    }
    for(size_t i=0;i<KM_COUNT(x11_names);++i)
        if(!strcasecmp(x11_names[i].name,name)) return x11_names[i].rgb|KM_COLOUR_RGB;
    return KM_COLOUR_NONE;
}
int32_t km_colour_parse(const char *s) {
    if(*s=='#' && strlen(s)==7) {
        if(strspn(s+1,"0123456789abcdefABCDEF")!=6) return KM_COLOUR_NONE;
        unsigned rgb; sscanf(s+1,"%x",&rgb);
        return KM_COLOUR_RGB|(int32_t)rgb;
    }
    size_t prefix=!strncasecmp(s,"colour",6)?6:!strncasecmp(s,"color",5)?5:0;
    if(prefix) {
        int64_t n;
        return km_number(s+prefix,0,255,&n,NULL)?KM_COLOUR_256|(int32_t)n:KM_COLOUR_NONE;
    }
    if(!strcasecmp(s,"default")) return KM_COLOUR_DEFAULT;
    if(!strcasecmp(s,"terminal")) return KM_COLOUR_TERMINAL;
    for(unsigned i=0;i<KM_THEME_COLOURS;++i)
        if(!strcasecmp(s,themes[i].name)) return KM_COLOUR_THEME|(int32_t)i;
    for(int i=0;i<8;++i) {
        char number[3]={(char)('0'+i)},bright[3]={'9',(char)('0'+i)};
        if(!strcasecmp(s,basic_names[i]) || !strcmp(s,number)) return i;
        if((!strncasecmp(s,"bright",6) && !strcasecmp(s+6,basic_names[i])) || !strcmp(s,bright)) return 90+i;
    }
    return by_name(s);
}
int32_t km_colour_parse_x11(const char *s) {
    unsigned r,g,b; int dr,dg,db; double c,m,y,k=0; size_t n=strlen(s);
    if((n==12 && sscanf(s,"rgb:%02x/%02x/%02x",&r,&g,&b)==3) ||
       (n==7 && sscanf(s,"#%02x%02x%02x",&r,&g,&b)==3)) return KM_RGB(r&0xFF,g&0xFF,b&0xFF);
    if(sscanf(s,"%d,%d,%d",&dr,&dg,&db)==3) return KM_RGB(dr&0xFF,dg&0xFF,db&0xFF);
    if((n==18 && sscanf(s,"rgb:%04x/%04x/%04x",&r,&g,&b)==3) ||
       (n==13 && sscanf(s,"#%04x%04x%04x",&r,&g,&b)==3))
        return KM_RGB(r>>8&0xFF,g>>8&0xFF,b>>8&0xFF);
    if((sscanf(s,"cmyk:%lf/%lf/%lf/%lf",&c,&m,&y,&k)==4 || sscanf(s,"cmy:%lf/%lf/%lf",&c,&m,&y)==3) &&
       c>=0 && c<=1 && m>=0 && m<=1 && y>=0 && y<=1 && k>=0 && k<=1)
        return KM_RGB((uint8_t)((1-c)*(1-k)*255),(uint8_t)((1-m)*(1-k)*255),(uint8_t)((1-y)*(1-k)*255));
    while(*s==' ') ++s;
    n=strlen(s);
    while(n && s[n-1]==' ') --n;
    char *name=km_strndup(s,n); int32_t found=by_name(name);
    km_free(name); return found;
}

static int squared(int a, int b) { return (a-b)*(a-b); }
int32_t km_colour_find_rgb(uint8_t r, uint8_t g, uint8_t b) {
    /* xterm has a cube of 6*6*6 colours and 24 greys. Take the nearest of each, then the
     * better of the two. The steps of the cube are not even. */
    static const int steps[6]={0,0x5F,0x87,0xAF,0xD7,0xFF};
    const int want[3]={r,g,b}; int index=16,distance=0,weight=36;
    for(int i=0;i<3;++i,weight/=6) {
        int step=want[i]<48?0:want[i]<114?1:(want[i]-35)/40;
        index+=weight*step; distance+=squared(steps[step],want[i]);
    }
    if(!distance) return KM_COLOUR_256|index;
    int average=(r+g+b)/3,grey=average>238?23:(average-3)/10,level=8+10*grey;
    if(squared(level,r)+squared(level,g)+squared(level,b)<distance) index=232+grey;
    return KM_COLOUR_256|index;
}
int32_t km_colour_to_rgb(int32_t c) {
    if(c<0) return KM_COLOUR_NONE;
    if(c&KM_COLOUR_RGB) return c;
    if((c&KM_COLOUR_256) || c<8) return rgb_of_256[c&0xFF]|KM_COLOUR_RGB;
    if(c>=90 && c<98) return rgb_of_256[8+c-90]|KM_COLOUR_RGB;
    return KM_COLOUR_NONE;
}
int32_t km_colour_256_to_16(int32_t c) { return nearest_of_16[c&0xFF]; }
int32_t km_colour_dim(int32_t c, unsigned percent) {
    if(!percent || c<0 || km_colour_is_default(c) || (c&KM_COLOUR_THEME)) return c;
    if(percent>=100) return KM_RGB(0,0,0);
    if((c=km_colour_to_rgb(c))==KM_COLOUR_NONE) return c;
    unsigned keep=100-percent,rgb=(unsigned)c;
    return KM_RGB((rgb>>16&0xFF)*keep/100,(rgb>>8&0xFF)*keep/100,(rgb&0xFF)*keep/100);
}
int km_colour_is_light(int32_t c) {
    /* White counts as light although the table's white is only a light grey. */
    if(c==0 || c==90) return 0;
    if(c==7 || c==97) return 1;
    if((c=km_colour_to_rgb(c))==KM_COLOUR_NONE) return -1;
    return (c>>16&0xFF)+(c>>8&0xFF)+(c&0xFF)>382;
}
unsigned km_colour_sgr(int32_t c, int base, int out[5]) {
    if(c<0) return 0;
    if(c&KM_COLOUR_THEME) {
        c=km_colour_theme_terminal(c&0xFF);
        if(c==KM_COLOUR_DEFAULT) { out[0]=base+9; return 1; }
        if(base==50) c|=KM_COLOUR_256;
    }
    if(c&KM_COLOUR_256) { out[0]=base+8; out[1]=5; out[2]=c&0xFF; return 3; }
    if(c&KM_COLOUR_RGB) {
        out[0]=base+8; out[1]=2; out[2]=c>>16&0xFF; out[3]=c>>8&0xFF; out[4]=c&0xFF;
        return 5;
    }
    /* Underlines have no short form, not even for the default. */
    if(base==50) return 0;
    if(c<8) out[0]=base+c;
    else if(c==KM_COLOUR_DEFAULT) out[0]=base+9;
    else if(c>=90 && c<98) out[0]=base-30+c;
    else return 0;
    return 1;
}

int32_t km_palette_get(const KmPalette *p, int32_t c) {
    if(!p || c<0) return KM_COLOUR_NONE;
    if(c>=90 && c<98) c=8+c-90;
    else if(c&KM_COLOUR_256) c&=0xFF;
    else if(c>=8) return KM_COLOUR_NONE;
    if(p->entries && p->entries[c]!=KM_COLOUR_NONE) return p->entries[c];
    return p->defaults?p->defaults[c]:KM_COLOUR_NONE;
}
static void palette_changed(KmPalette *p) { static uint64_t last; p->revision=++last; }
bool km_palette_set(KmPalette *p, unsigned index, int32_t colour) {
    if(!p || index>255 || (colour==KM_COLOUR_NONE && !p->entries)) return false;
    if(!p->entries) {
        p->entries=km_realloc(NULL,256,sizeof(*p->entries));
        for(int i=0;i<256;++i) p->entries[i]=KM_COLOUR_NONE;
    }
    p->entries[index]=colour; palette_changed(p); return true;
}
void km_palette_set_defaults(KmPalette *p, const int32_t *colours) {
    if(p->defaults || colours) palette_changed(p);
    km_free(p->defaults); p->defaults=NULL;
    if(!colours) return;
    p->defaults=km_realloc(NULL,256,sizeof(*p->defaults));
    memcpy(p->defaults,colours,256*sizeof(*p->defaults));
}
void km_palette_clear(KmPalette *p) {
    if(!p) return;
    if(p->entries) palette_changed(p);
    p->fg=p->bg=KM_COLOUR_DEFAULT; km_free(p->entries); p->entries=NULL;
}
void km_palette_free(KmPalette *p) { km_palette_clear(p); if(p) km_palette_set_defaults(p,NULL); }

/* In the order tmux prints them. */
static const struct { const char *name; unsigned bit; } attributes[]={
    {"acs",KM_ATTR_CHARSET},{"bright",KM_ATTR_BRIGHT},{"dim",KM_ATTR_DIM},
    {"underscore",KM_ATTR_UNDERSCORE},{"blink",KM_ATTR_BLINK},{"reverse",KM_ATTR_REVERSE},
    {"hidden",KM_ATTR_HIDDEN},{"italics",KM_ATTR_ITALICS},{"strikethrough",KM_ATTR_STRIKETHROUGH},
    {"double-underscore",KM_ATTR_UNDERSCORE_2},{"curly-underscore",KM_ATTR_UNDERSCORE_3},
    {"dotted-underscore",KM_ATTR_UNDERSCORE_4},{"dashed-underscore",KM_ATTR_UNDERSCORE_5},
    {"overline",KM_ATTR_OVERLINE},{"noattr",KM_ATTR_NOATTR},
};
const char *km_attributes_name(unsigned attr) {
    static char text[256]; size_t used=0;
    if(!attr) return "none";
    text[0]=0;
    for(size_t i=0;i<KM_COUNT(attributes);++i) if(attr&attributes[i].bit)
        used+=(size_t)snprintf(text+used,sizeof(text)-used,"%s%s",used?",":"",attributes[i].name);
    return text;
}
int km_attributes_parse(const char *s) {
    static const char separators[]=" ,|";
    if(!*s || strchr(separators,*s) || strchr(separators,s[strlen(s)-1])) return -1;
    if(!strcasecmp(s,"default") || !strcasecmp(s,"none")) return 0;
    unsigned found=0;
    while(*s) {
        size_t n=strcspn(s,separators),i=0;
        /* "noattr" can be printed but is set by the style parser, not here. */
        while(i<KM_COUNT(attributes)-1 &&
              (strlen(attributes[i].name)!=n || strncasecmp(s,attributes[i].name,n))) ++i;
        if(i<KM_COUNT(attributes)-1) found|=attributes[i].bit;
        else if(n==4 && !strncasecmp(s,"bold",4)) found|=KM_ATTR_BRIGHT;
        else return -1;
        s+=n; s+=strspn(s,separators);
    }
    return (int)found;
}

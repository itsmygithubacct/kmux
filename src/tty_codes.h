/* SPDX-License-Identifier: ISC */
/* The list of capabilities from tty-term.c of tmux 3.8a.
 *
 * Copyright (c) 2008 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#ifndef KMUX_TTY_CODES_H
#define KMUX_TTY_CODES_H
/* Every terminfo capability kmux uses: X(code, type, name, place in a compiled entry). The place
 * is -1 for names that are not in the standard list and are looked up as extended ones.
 * The order is tmux's, because show-messages -T prints the number. */
#define KM_TTY_CODES(X) \
    X(ACSC,STRING,acsc,146) X(AM,FLAG,am,1) X(AX,FLAG,AX,-1) X(BCE,FLAG,bce,28)                   \
    X(BEL,STRING,bel,1) X(BIDI,STRING,Bidi,-1) X(BLINK,STRING,blink,26) X(BOLD,STRING,bold,27)    \
    X(CIVIS,STRING,civis,13) X(CLEAR,STRING,clear,5) X(CLMG,STRING,Clmg,-1) X(CMG,STRING,Cmg,-1)  \
    X(CNORM,STRING,cnorm,16) X(COLORS,NUMBER,colors,13) X(CR,STRING,Cr,-1) X(CS,STRING,Cs,-1)     \
    X(CSR,STRING,csr,3) X(CUB,STRING,cub,111) X(CUB1,STRING,cub1,14) X(CUD,STRING,cud,107)        \
    X(CUD1,STRING,cud1,11) X(CUF,STRING,cuf,112) X(CUF1,STRING,cuf1,17) X(CUP,STRING,cup,10)      \
    X(CUU,STRING,cuu,114) X(CUU1,STRING,cuu1,19) X(CVVIS,STRING,cvvis,20) X(DCH,STRING,dch,105)   \
    X(DCH1,STRING,dch1,21) X(DIM,STRING,dim,30) X(DL,STRING,dl,106) X(DL1,STRING,dl1,22)          \
    X(DSBP,STRING,Dsbp,-1) X(DSEKS,STRING,Dseks,-1) X(DSESC,STRING,Dsesc,-1)                      \
    X(DSFCS,STRING,Dsfcs,-1) X(DSMG,STRING,Dsmg,-1) X(E3,STRING,E3,-1) X(ECH,STRING,ech,37)       \
    X(ED,STRING,ed,7) X(EL,STRING,el,6) X(EL1,STRING,el1,269) X(ENACS,STRING,enacs,155)           \
    X(ENBP,STRING,Enbp,-1) X(ENEKS,STRING,Eneks,-1) X(ENESC,STRING,Enesc,-1)                      \
    X(ENFCS,STRING,Enfcs,-1) X(ENMG,STRING,Enmg,-1) X(FSL,STRING,fsl,47) X(HLS,STRING,Hls,-1)     \
    X(HOME,STRING,home,12) X(HPA,STRING,hpa,8) X(ICH,STRING,ich,108) X(ICH1,STRING,ich1,52)       \
    X(IL,STRING,il,110) X(IL1,STRING,il1,53) X(IND,STRING,ind,129) X(INDN,STRING,indn,109)        \
    X(INVIS,STRING,invis,32) X(KCBT,STRING,kcbt,148) X(KCUB1,STRING,kcub1,79)                     \
    X(KCUD1,STRING,kcud1,61) X(KCUF1,STRING,kcuf1,83) X(KCUU1,STRING,kcuu1,87)                    \
    X(KDC2,STRING,kDC,191) X(KDC3,STRING,kDC3,-1) X(KDC4,STRING,kDC4,-1) X(KDC5,STRING,kDC5,-1)   \
    X(KDC6,STRING,kDC6,-1) X(KDC7,STRING,kDC7,-1) X(KDCH1,STRING,kdch1,59) X(KDN2,STRING,kDN,-1)  \
    X(KDN3,STRING,kDN3,-1) X(KDN4,STRING,kDN4,-1) X(KDN5,STRING,kDN5,-1) X(KDN6,STRING,kDN6,-1)   \
    X(KDN7,STRING,kDN7,-1) X(KEND,STRING,kend,164) X(KEND2,STRING,kEND,194)                       \
    X(KEND3,STRING,kEND3,-1) X(KEND4,STRING,kEND4,-1) X(KEND5,STRING,kEND5,-1)                    \
    X(KEND6,STRING,kEND6,-1) X(KEND7,STRING,kEND7,-1) X(KF1,STRING,kf1,66)                        \
    X(KF10,STRING,kf10,67) X(KF11,STRING,kf11,216) X(KF12,STRING,kf12,217)                        \
    X(KF13,STRING,kf13,218) X(KF14,STRING,kf14,219) X(KF15,STRING,kf15,220)                       \
    X(KF16,STRING,kf16,221) X(KF17,STRING,kf17,222) X(KF18,STRING,kf18,223)                       \
    X(KF19,STRING,kf19,224) X(KF2,STRING,kf2,68) X(KF20,STRING,kf20,225) X(KF21,STRING,kf21,226)  \
    X(KF22,STRING,kf22,227) X(KF23,STRING,kf23,228) X(KF24,STRING,kf24,229)                       \
    X(KF25,STRING,kf25,230) X(KF26,STRING,kf26,231) X(KF27,STRING,kf27,232)                       \
    X(KF28,STRING,kf28,233) X(KF29,STRING,kf29,234) X(KF3,STRING,kf3,69) X(KF30,STRING,kf30,235)  \
    X(KF31,STRING,kf31,236) X(KF32,STRING,kf32,237) X(KF33,STRING,kf33,238)                       \
    X(KF34,STRING,kf34,239) X(KF35,STRING,kf35,240) X(KF36,STRING,kf36,241)                       \
    X(KF37,STRING,kf37,242) X(KF38,STRING,kf38,243) X(KF39,STRING,kf39,244) X(KF4,STRING,kf4,70)  \
    X(KF40,STRING,kf40,245) X(KF41,STRING,kf41,246) X(KF42,STRING,kf42,247)                       \
    X(KF43,STRING,kf43,248) X(KF44,STRING,kf44,249) X(KF45,STRING,kf45,250)                       \
    X(KF46,STRING,kf46,251) X(KF47,STRING,kf47,252) X(KF48,STRING,kf48,253)                       \
    X(KF49,STRING,kf49,254) X(KF5,STRING,kf5,71) X(KF50,STRING,kf50,255) X(KF51,STRING,kf51,256)  \
    X(KF52,STRING,kf52,257) X(KF53,STRING,kf53,258) X(KF54,STRING,kf54,259)                       \
    X(KF55,STRING,kf55,260) X(KF56,STRING,kf56,261) X(KF57,STRING,kf57,262)                       \
    X(KF58,STRING,kf58,263) X(KF59,STRING,kf59,264) X(KF6,STRING,kf6,72) X(KF60,STRING,kf60,265)  \
    X(KF61,STRING,kf61,266) X(KF62,STRING,kf62,267) X(KF63,STRING,kf63,268) X(KF7,STRING,kf7,73)  \
    X(KF8,STRING,kf8,74) X(KF9,STRING,kf9,75) X(KHOM2,STRING,kHOM,199) X(KHOM3,STRING,kHOM3,-1)   \
    X(KHOM4,STRING,kHOM4,-1) X(KHOM5,STRING,kHOM5,-1) X(KHOM6,STRING,kHOM6,-1)                    \
    X(KHOM7,STRING,kHOM7,-1) X(KHOME,STRING,khome,76) X(KIC2,STRING,kIC,200)                      \
    X(KIC3,STRING,kIC3,-1) X(KIC4,STRING,kIC4,-1) X(KIC5,STRING,kIC5,-1) X(KIC6,STRING,kIC6,-1)   \
    X(KIC7,STRING,kIC7,-1) X(KICH1,STRING,kich1,77) X(KIND,STRING,kind,84)                        \
    X(KLFT2,STRING,kLFT,201) X(KLFT3,STRING,kLFT3,-1) X(KLFT4,STRING,kLFT4,-1)                    \
    X(KLFT5,STRING,kLFT5,-1) X(KLFT6,STRING,kLFT6,-1) X(KLFT7,STRING,kLFT7,-1)                    \
    X(KMOUS,STRING,kmous,355) X(KNP,STRING,knp,81) X(KNXT2,STRING,kNXT,204)                       \
    X(KNXT3,STRING,kNXT3,-1) X(KNXT4,STRING,kNXT4,-1) X(KNXT5,STRING,kNXT5,-1)                    \
    X(KNXT6,STRING,kNXT6,-1) X(KNXT7,STRING,kNXT7,-1) X(KPP,STRING,kpp,82)                        \
    X(KPRV2,STRING,kPRV,206) X(KPRV3,STRING,kPRV3,-1) X(KPRV4,STRING,kPRV4,-1)                    \
    X(KPRV5,STRING,kPRV5,-1) X(KPRV6,STRING,kPRV6,-1) X(KPRV7,STRING,kPRV7,-1)                    \
    X(KRI,STRING,kri,85) X(KRIT2,STRING,kRIT,210) X(KRIT3,STRING,kRIT3,-1)                        \
    X(KRIT4,STRING,kRIT4,-1) X(KRIT5,STRING,kRIT5,-1) X(KRIT6,STRING,kRIT6,-1)                    \
    X(KRIT7,STRING,kRIT7,-1) X(KUP2,STRING,kUP,-1) X(KUP3,STRING,kUP3,-1) X(KUP4,STRING,kUP4,-1)  \
    X(KUP5,STRING,kUP5,-1) X(KUP6,STRING,kUP6,-1) X(KUP7,STRING,kUP7,-1) X(MS,STRING,Ms,-1)       \
    X(NCV,NUMBER,ncv,15) X(NOBR,STRING,Nobr,-1) X(OL,STRING,ol,-1) X(OP,STRING,op,297)            \
    X(RECT,STRING,Rect,-1) X(REV,STRING,rev,34) X(RGB,FLAG,RGB,-1) X(RI,STRING,ri,130)            \
    X(RIN,STRING,rin,113) X(RMACS,STRING,rmacs,38) X(RMCUP,STRING,rmcup,40)                       \
    X(RMKX,STRING,rmkx,88) X(SE,STRING,Se,-1) X(SETAB,STRING,setab,360)                           \
    X(SETAF,STRING,setaf,359) X(SETAL,STRING,setal,-1) X(SETRGBB,STRING,setrgbb,-1)               \
    X(SETRGBF,STRING,setrgbf,-1) X(SETULC,STRING,Setulc,-1) X(SETULC1,STRING,Setulc1,-1)          \
    X(SGR0,STRING,sgr0,39) X(SITM,STRING,sitm,311) X(SMACS,STRING,smacs,25)                       \
    X(SMCUP,STRING,smcup,28) X(SMKX,STRING,smkx,89) X(SMOL,STRING,Smol,-1)                        \
    X(SMSO,STRING,smso,35) X(SMUL,STRING,smul,36) X(SMULX,STRING,Smulx,-1)                        \
    X(SMXX,STRING,smxx,-1) X(SPB,STRING,Spb,-1) X(SXL,FLAG,Sxl,-1) X(SS,STRING,Ss,-1)             \
    X(SWD,STRING,Swd,-1) X(SYNC,STRING,Sync,-1) X(TC,FLAG,Tc,-1) X(TSL,STRING,tsl,135)            \
    X(U8,NUMBER,U8,-1) X(VPA,STRING,vpa,127) X(XT,FLAG,XT,-1) X(XENL,FLAG,xenl,4)                 \
    X(REP,STRING,rep,121)
typedef enum {
#define KM_TTY_CODE(code,type,name,place) KM_TTYC_##code,
    KM_TTY_CODES(KM_TTY_CODE)
#undef KM_TTY_CODE
    KM_TTYC_COUNT
} KmTtyCode;
/* xenl and rep are ours: tmux does not read them and does not print them. */
enum { KM_TTYC_TMUX_COUNT=KM_TTYC_XENL };
typedef enum { KM_TTY_NONE, KM_TTY_STRING, KM_TTY_NUMBER, KM_TTY_FLAG } KmTtyCodeType;
typedef struct { const char *name; KmTtyCodeType type; int place; } KmTtyCodeInfo;
extern const KmTtyCodeInfo km_tty_codes[KM_TTYC_COUNT];
#endif

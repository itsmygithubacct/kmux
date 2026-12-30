/* SPDX-License-Identifier: MIT */
#ifndef KMUX_CHOOSE_H
#define KMUX_CHOOSE_H
#include "tree.h"
/* The modes that list something, and what they share beside the list itself. */
extern const KmMode km_choose_tree_mode,km_choose_client_mode,km_choose_buffer_mode,km_customize_mode,km_switcher_mode;

#define KM_CHOOSE_KEYS "#{?#{e|<:#{line},10},#{line},#{e|<:#{line},36},M-#{a:#{e|+:97,#{e|-:#{line},10}}}}"
char *km_choose_text(const KmArgs *, char flag, const char *otherwise); /* caller frees; args may be NULL */
KmKey km_choose_key(KmFormat *, const char *format, unsigned line); /* for a line, from -K; frees the KmFormat */
#define KM_CHOOSE_HELP(key,text) "#[fg=themelightgrey]" key " #[#{E:tree-mode-border-style},acs]x#[default] " text
/* A line of the info view: a name of 13 columns, a border and the text. */
#define KM_CHOOSE_INFO(name,text) "#[fg=themelightgrey]" name " #[#{E:tree-mode-border-style},acs]x#[default] " text
enum { KM_CHOOSE_INFO_COLUMN=14 };
#endif

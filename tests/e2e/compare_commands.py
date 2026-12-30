#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""compare_commands.py REFERENCE CANDIDATE [GROUP ...]

Runs many command lines with tmux and with kmux and shows where output, errors or exit status differ.
Nobody is attached; compare.py looks at clients and screens. Only for a VM: the programs under test start
shells. To run it: KMUX_COMPARE_SCRIPT=tests/e2e/compare_commands.py vm/compare build/kmux [GROUP ...]
Exit status: 0 the same, 1 differences.

In GROUPS each line is one command line. "~ N" waits N seconds, "< TEXT" gives the next one stdin, FOLDER is
the folder of the side."""
import difflib, os, re, shlex, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

WINDOWS = "-F '#{window_index}:#{window_name} #{window_flags} #{window_panes} #{window_width}x#{window_height} #{window_id}'"
PANES = ("-F '#{window_index}.#{pane_index} #{pane_id} #{pane_width}x#{pane_height} #{pane_left},#{pane_top} "
         "a#{pane_active} f#{pane_floating_flag} z#{pane_z} m#{pane_marked}'")
# Names that follow the program depend on timing.
START = "new-session -d -s one -x 80 -y 24 cat ; set-option -g automatic-rename off\n"
GROUPS = {
"sessions": START + """
new-session -d -s two -x 100 -y 30 cat
new-session -d -s one
new-session -d -s 'a.b:c' cat
new-session -d -s '' cat
new-session -d -t one -s three
new-session -d -t one -n name cat
new-session -d -t one cat
new-session -d -t new-group -s four cat
new-session -d -x bad cat
new-session -d -x 0 cat
new-session -d -y 100000 cat
new-session -d -P -F '#{session_name}:#{window_index}' cat
new-session -dP cat
new-session -d -e BAD cat
new-session -d -e A=b -s env cat
show-environment -t env A
new-session -d -c /tmp -s folder cat
display-message -p -t folder '#{session_path}'
list-sessions
list-sessions -F '#{session_name} #{session_windows} #{session_group} #{session_group_size} #{session_grouped} #{session_group_list}'
list-sessions -f '#{==:#{session_name},one}' -F '#{session_name}'
list-sessions -O name -F '#{session_name}'
list-sessions -O creation -r -F '#{session_name}'
list-sessions -O bad -F '#{session_name}'
has-session -t one
has-session -t on
has-session -t =on
has-session -t 'o*'
has-session -t '$0'
has-session -t '$99'
has-session -t 'f*'
rename-session -t two three
rename-session -t two second
rename-session -t two again
rename-session -t second 'x:y.z'
rename-session -t one ''
list-sessions -F '#{session_id} #{session_name}'
kill-session -t nothing
kill-session -t three
kill-session -a -t one
list-sessions -F '#{session_name}'
attach-session
attach-session -t nothing
switch-client -t one
detach-client
detach-client -s one
lock-session -t one
list-clients
suspend-client
kill-session
~ 0.5
list-sessions
""",
"windows": START + f"""
new-window -d cat
new-window -d -n named cat
new-window -d -n 'bad:name.x' cat
new-window -d -t 9 cat
new-window -d -t 9 cat
new-window -d -k -t 9 -n killed cat
new-window -d -a -t 0 -n after cat
new-window -d -b -t 0 -n before cat
new-window -S -n named
new-window -d -t one:bad cat
new-window -d -t none:3 cat
new-window -P -F '#{{window_index}} #{{pane_id}}' cat
new-window -dP cat
list-windows {WINDOWS}
list-windows -a -F '#{{session_name}}:#{{window_index}}'
list-windows -t nothing
list-windows -f '#{{==:#{{window_name}},named}}' {WINDOWS}
list-windows -O name -F '#{{window_index}}:#{{window_name}}'
list-windows -O size -r -F '#{{window_index}}'
select-window -t 0
select-window -t nothing
select-window -t 77
select-window -n
select-window -p
select-window -l
select-window -T -t 0
last-window
next-window
previous-window
next-window -a
previous-window -a
list-windows {WINDOWS}
rename-window -t 0 new-name
rename-window -t 0 ''
rename-window -t 0 'with space#{{pane_id}}'
display-message -p -t 0 '#{{window_name}}'
move-window -s 0 -t 20
move-window -s 20 -t 9
move-window -k -s 20 -t 9
move-window -r
list-windows {WINDOWS}
move-window -a -s 0 -t 2
move-window -b -s 0 -t 2
move-window -s 55 -t 3
new-session -d -s two -x 60 -y 20 cat
link-window -s one:0 -t two:
link-window -s one:0 -t two:0
link-window -k -s one:1 -t two:0
list-windows -t two {WINDOWS}
display-message -p -t two:0 '#{{window_linked}} #{{window_linked_sessions}} #{{window_linked_sessions_list}}'
unlink-window -t one:2
unlink-window -k -t one:2
unlink-window -t two:0
swap-window -s one:0 -t one:1
swap-window -d -s one:0 -t two:1
swap-window -s one:0 -t two:88
list-windows -a -F '#{{session_name}}:#{{window_index}} #{{window_id}} #{{window_active}}'
kill-window -t one:0
kill-window -t one:77
kill-window -a -t one:1
list-windows -t one {WINDOWS}
respawn-window -t one:1 cat
respawn-window -k -t one:1 cat
respawn-window -k -t one:1 -e BAD cat
set -g base-index 5
new-window -d cat
set renumber-windows on
move-window -r
list-windows -t one {WINDOWS}
kill-window -t one:5
list-windows -t one {WINDOWS}
""",
"panes": START + f"""
split-window -d cat
split-window -d -h cat
split-window -d -v -l 5 cat
split-window -d -h -l 25% cat
split-window -d -l bad cat
split-window -d -l 200% cat
split-window -d -p 30 cat
split-window -d -b -t 1 cat
split-window -d -f -h cat
split-window -d -P -F '#{{pane_id}} #{{pane_index}}' cat
split-window -d -t %99 cat
split-window -d -t :.42 cat
split-window -d -e A cat
list-panes {PANES}
list-panes -s -F '#{{pane_id}}'
list-panes -a -F '#{{session_name}} #{{pane_id}}'
list-panes -t nothing
list-panes -f '#{{==:#{{pane_index}},1}}' {PANES}
list-panes -O size -F '#{{pane_id}}'
list-panes -O z -r -F '#{{pane_id}}'
list-panes
select-pane -t 1
select-pane -t 99
select-pane -U
select-pane -D
select-pane -L
select-pane -R
last-pane
select-pane -l
select-pane -t 0 -T 'my title'
display-message -p '#{{pane_title}} #{{pane_index}}'
select-pane -t 0 -d
display-message -p '#{{pane_input_off}}'
select-pane -t 0 -e
select-pane -t 0 -P bg=red
select-pane -t 0 -g
select-pane -t 0 -P bg=nonsense
select-pane -m -t 1
list-panes {PANES}
swap-pane
swap-pane -s 0 -t 2
swap-pane -d -s 0 -t 2
swap-pane -U
swap-pane -D
swap-pane -s 0 -t %99
select-pane -M
list-panes {PANES}
resize-pane -t 0 -x 20
resize-pane -t 0 -y 6
resize-pane -t 0 -x 50%
resize-pane -t 0 -R 5
resize-pane -t 0 -L
resize-pane -t 0 -D 2
resize-pane -t 0 -U 100
resize-pane -t 0 -x bad
resize-pane -t 0 -D bad
resize-pane -Z -t 1
display-message -p '#{{window_zoomed_flag}} #{{pane_index}} #{{pane_width}}x#{{pane_height}}'
list-panes {PANES}
resize-pane -Z
break-pane -d -s 1 -n broken
break-pane -d -s 1 -P
break-pane -d -s 1 -t 1
list-windows {WINDOWS}
join-pane -d -s one:1.0 -t one:0.0
join-pane -d -h -b -s one:2.0 -t one:0.1 -l 10
join-pane -s one:0.0 -t one:0.0
join-pane -s one:0.0 -t %99
move-pane -d -s 0 -t 2
list-panes {PANES}
kill-pane -t 1
kill-pane -t %99
kill-pane -a -t 0
list-panes {PANES}
respawn-pane -t 0 cat
respawn-pane -k -t 0 cat
respawn-pane -k -c /tmp -t 0 cat
display-message -p '#{{pane_start_path}} #{{pane_start_command}} #{{pane_dead}}'
kill-pane
list-sessions
""",
"floating": START + f"""
new-pane -d -x 20 -y 5 cat
new-pane -d -x 20 -y 5 -X 10 -Y 3 cat
new-pane -d -x 50% -y 30% -X 0 -Y 0 cat
new-pane -d -x bad cat
new-pane -d -y 0 cat
new-pane -d -X 1000 cat
new-pane -d -L cat
new-pane -d cat
new-pane -P -F '#{{pane_id}} #{{pane_floating_flag}}' cat
list-panes {PANES}
select-pane -t 1
list-panes {PANES}
move-pane -t 1 -X 5 -Y 6
move-pane -t 1 -U 2
move-pane -t 1 -R 3
move-pane -t 1 -P centre
move-pane -t 1 -P bottom-right
move-pane -t 1 -P nowhere
move-pane -t 1 -P back
move-pane -t 1 -P forward
move-pane -t 1 -P backward-loop
move-pane -t 1 -z 1
move-pane -t 1 -z bad
move-pane -t 0 -P back
list-panes {PANES}
resize-pane -t 1 -x 30 -y 8
resize-pane -t 1 -L 3
resize-pane -t 1 -x 1
split-window -d -t 1 cat
resize-pane -Z -t 1
list-panes {PANES}
resize-pane -Z
break-pane -W -d -s 0
join-pane -s 2 -t 0
list-panes {PANES}
new-pane -O -d -x 10 -y 4 cat
new-pane -O -d -x 10 -y 4 cat
display-message -p '#{{window_flags}} #{{pane_modal_flag}}'
select-pane -t 0
list-panes {PANES}
""",
"layouts": START + f"""
split-window -d cat
split-window -d cat
split-window -d -h cat
select-layout even-horizontal
list-panes {PANES}
select-layout even-vertical
list-panes {PANES}
select-layout main-horizontal
list-panes {PANES}
select-layout main-vertical
list-panes {PANES}
select-layout main-vertical-mirrored
select-layout main-horizontal-mirrored
select-layout tiled
list-panes {PANES}
select-layout nonsense
select-layout even
select-layout m
next-layout
display-message -p '#{{window_layout}}'
previous-layout
display-message -p '#{{window_layout}}'
select-layout -o
display-message -p '#{{window_layout}}'
select-layout -E
select-layout -n
select-layout -p
select-layout
display-message -p '#{{window_layout}}'
display-message -p '#{{window_visible_layout}}'
select-layout '{{}}'
select-layout 'b25d,80x24,0,0,0'
select-layout '0000,80x24,0,0,0'
rotate-window
rotate-window -D
rotate-window -U
list-panes {PANES}
resize-window -x 100 -y 40
list-panes {PANES}
resize-window -L 10
resize-window -D
resize-window -x bad
resize-window -A
resize-window -a
display-message -p '#{{window_width}}x#{{window_height}}'
set -w main-pane-width 30
select-layout main-vertical
display-message -p '#{{window_layout}}'
set -w pane-border-status top
select-layout tiled
list-panes {PANES}
""",
"options": START + """
set-option -g status-left hello
show-options -g status-left
show-options -gv status-left
show-options status-left
show-options -A status-left
set-option status-left mine
show-options
set-option -u status-left
show-options
set-option -a status-left more
show-options status-left
set-option nonsense 1
set-option -q nonsense 1
show-options nonsense
show-options -q nonsense
set-option stat on
set-option status maybe
set-option status
show-options status
set-option status 3
set-option status 9
set-option history-limit bad
set-option history-limit -5
set-option -g @user value
show-options -g @user
show-options -gv @user
show-options @user
set-option -o @user again
set-option -go @user again
set-option -gu @user
show-options -g @user
set-option -w mode-keys vi
show-options -w
show-window-options
set-window-option mode-keys emacs
show-options -wv mode-keys
set-option -p remain-on-exit on
show-options -p
set-option -s escape-time 5
show-options -s escape-time
set-option -F @x '#{session_name}'
show-options @x
set-option -t none status on
set-option -t one:0 -w synchronize-panes on
show-options -s command-alias
set-option -s 'command-alias[50]' 'zz=display-message -p alias-works'
zz
show-options -s 'command-alias[50]'
set-option -su 'command-alias[50]'
set-option -s 'command-alias[bad' x
set-option -g update-environment 'A B'
show-options -g update-environment
set-option -ga update-environment ' C'
show-options -g update-environment
set-option -g status-style bg=red,nonsense
set-option -g status-style bg=red
set-option -ga status-style fg=blue
show-options -g status-style
set-option -g prefix C-a
show-options -g prefix
set-option -g prefix nonsense
set-option -g default-shell /none
set-option -U -w mode-keys
show-options -gH alert-bell
set-option -g window-size bad
show-options -g window-size
show-options -s
""",
"hooks": START + """
set-hook -g after-new-window 'set -g @hooked "#{hook}"'
new-window -d cat
show-options -gv @hooked
show-hooks -g after-new-window
show-hooks
set-hook -g after-new-window[3] 'set -g @second 1'
show-hooks -g after-new-window
set-hook -ag after-new-window 'set -g @third 1'
show-hooks -g after-new-window
set-hook -R after-new-window
show-options -gv @second
set-hook -gu after-new-window[3]
show-hooks -g after-new-window
set-hook -gu after-new-window
show-hooks -g after-new-window
set-hook -g nonsense 'kill-server'
set-hook -g after-new-window 'nonsense'
set-hook -g window-renamed 'set -gF @named "#{hook_window_name}"'
rename-window fresh
show-options -gv @named
set-hook session-renamed 'set -gF @session "#{hook_session_name}"'
rename-session other
show-options -gv @session
set-hook -g @mine 'set -g @fired yes'
set-hook -R @mine
show-options -gv @fired
set-hook -g pane-died 'display-message x' ; show-hooks -g pane-died
set-hook -w window-linked 'set -g @linked 1'
show-hooks -w
""",
"environment": START + """
set-environment A one
show-environment A
show-environment -s A
set-environment -g B 'two words'
show-environment -g B
show-environment -gs B
show-environment B
set-environment -r A
show-environment A
show-environment -s A
set-environment -u A
show-environment A
set-environment -gh SECRET x
show-environment -g SECRET
show-environment -gh SECRET
show-environment -gh
set-environment 'BAD=NAME' x
set-environment '' x
set-environment A
set-environment -r A x
set-environment -F C '#{session_name}'
show-environment
set-environment -t none A x
display-message -p '#{B} #{A} #{C}'
""",
"buffers": START + """
set-buffer hello
set-buffer 'more text'
list-buffers
list-buffers -F '#{buffer_name} #{buffer_size} #{buffer_sample}'
show-buffer
show-buffer -b buffer0
show-buffer -b none
set-buffer -b named 'some text'
set-buffer -a -b named ' and more'
show-buffer -b named
set-buffer -b named -n renamed
set-buffer -b none -n x
set-buffer -n
set-buffer -b buffer0 -n renamed
list-buffers -O name -F '#{buffer_name}'
list-buffers -O size -r -F '#{buffer_name}'
list-buffers -f '#{==:#{buffer_name},renamed}' -F '#{buffer_name}'
set-buffer
set-buffer ''
save-buffer FOLDER/saved
save-buffer -a FOLDER/saved
load-buffer -b loaded FOLDER/saved
show-buffer -b loaded
save-buffer -b none FOLDER/x
save-buffer /none/x
load-buffer /none/x
< from stdin
load-buffer -b in -
show-buffer -b in
save-buffer -b in -
delete-buffer -b none
delete-buffer -b in
delete-buffer
list-buffers -F '#{buffer_name}'
paste-buffer -b none
paste-buffer -p -b renamed
~ 0.3
capture-pane -p -S 0 -E 2
paste-buffer -d -s , -b loaded
~ 0.3
capture-pane -p -S 0 -E 6
list-buffers -F '#{buffer_name}'
set -g buffer-limit 2
set-buffer 1 ; set-buffer 2 ; set-buffer 3
list-buffers -F '#{buffer_name} #{buffer_sample}'
delete-buffer ; delete-buffer ; delete-buffer ; delete-buffer
show-buffer
""",
"keys": START + """
bind-key x display-message hi
list-keys -T prefix x
bind-key -n F5 'display-message a ; display-message b'
list-keys -T root F5
bind-key -r -N 'A note' -T mine C-M-Left select-pane -L
list-keys -T mine
list-keys -N -T mine
list-keys -Na -T mine
list-keys -T mine -F '#{key_string} #{key_table} #{key_repeat} #{key_note} #{key_command}'
bind-key -T mine 'M-;' { display-message one ; display-message two }
list-keys -T mine
bind-key nonsense-key display-message
bind-key
bind-key y nonsense-command
bind-key y display-message -Z
bind-key y
list-keys -T prefix y
unbind-key x
list-keys -T prefix x
unbind-key -q nonsense
unbind-key nonsense
unbind-key -a -T none
unbind-key -aq -T none
unbind-key -a -T mine
list-keys -T mine
unbind-key
list-keys -T none
list-keys -1 -T prefix
list-keys -T prefix
list-keys -T root
list-keys -N
list-keys -P pre -N
send-keys abc Enter
~ 0.3
capture-pane -p -S 0 -E 1
send-keys -l 'Enter ;'
send-keys -H 41 42
send-keys -N 3 z
send-keys Enter
~ 0.3
capture-pane -p -S 0 -E 3
send-keys -N bad z
send-keys -X cancel
send-keys -M
send-prefix
send-keys -K a
send-keys -t none a
""",
"shell": START + """
run-shell 'echo out; echo err >&2; exit 3'
run-shell 'exit 0'
run-shell
run-shell -d 0.1 'echo later'
run-shell -d bad 'echo later'
run-shell -C 'display-message -p inner'
run-shell -C 'nonsense'
run-shell 'echo #{session_name}'
run-shell 'kill -9 $$'
run-shell -c /tmp pwd
if-shell true 'display-message -p yes' 'display-message -p no'
if-shell false 'display-message -p yes' 'display-message -p no'
if-shell false 'display-message -p yes'
if-shell -F 1 'display-message -p yes' 'display-message -p no'
if-shell -F 0 'display-message -p yes' 'display-message -p no'
if-shell -F '#{session_name}' { display-message -p block }
if-shell true nonsense
if-shell -b true 'set -g @background 1'
~ 0.3
show -gv @background
wait-for -S early
wait-for early
wait-for -L lock
wait-for -U lock
wait-for -U lock
< set -g @a 1
source-file -
show -gv @a
source-file /none
source-file -q /none
source-file 'FOLDER/*.none'
run-shell 'printf "set -g @b 2\\nnonsense\\nset -g @c 3\\n" >FOLDER/bad.conf'
source-file FOLDER/bad.conf
show -gv @b
run-shell 'printf "%%if 1\\nset -g @d 4\\n%%endif\\nX=5\\nset -g @e $X\\n" >FOLDER/good.conf'
source-file -n FOLDER/good.conf
show -gv @d
source-file -v FOLDER/good.conf
show -gv @e
source-file -F 'FOLDER/#{l:good}.conf'
""",
"messages": START + """
display-message -p
display-message -p '#{session_name}:#{window_index}.#{pane_index} %%'
display-message -p -l '#{session_name}'
display-message -p -t none x
display-message -p -t one:0.0 '#{pane_id}'
display-message -p -F '#{pane_id}'
display-message -p -F a b
display-message -d bad -p x
display-message -p a b
display-message -p -v '#{?pane_active,yes,no}'
display-message hidden
list-commands
list-commands new-session
list-commands -F '#{command_list_name}' neww
list-commands nonsense
list-commands kill
list-commands -Z
show-messages -t none
clear-history
clear-history -H -t none
server-access
server-access -l
server-access -a nobody-here
server-access -a root
server-access -d root
server-access -a -d nobody
server-access -r -w nobody
server-access -a nobody
server-access -l
server-access -r nobody
server-access -l
server-access -a nobody
server-access -d nobody
server-access -d nobody
server-access -w nobody
refresh-client
refresh-client -t none
kill-session -t one extra
new-window -t
nonsense
new-window -Q
display
s
list-s
has -t one
""",
"targets": START + f"""
new-session -d -s only -x 80 -y 24 cat
new-window -d -t only: -n alpha cat
new-window -d -t only: -n beta cat
new-window -d -t only: -n alphabet cat
split-window -d -h -t only:alpha cat
split-window -d -v -t only:alpha.0 cat
""" + "".join(f"display-message -p -t '{t}' '#{{session_name}}:#{{window_index}}.#{{pane_index}} #{{pane_id}}'\n" for t in
    "only only: only:1 only:alpha only:=alpha only:alph only:bet only:*eta only:^ only:$ only:! only:+ only:- only:+2 only:-2 "
    "only:1.0 only:1.1 only:1.9 only:alpha.+ only:alpha.- only:alpha.! only:alpha.{top} only:alpha.{bottom} only:alpha.{left} "
    "only:alpha.{right} only:alpha.{top-left} only:alpha.{top-right} only:alpha.{bottom-left} only:alpha.{bottom-right} "
    "only:alpha.{up-of} only:alpha.{down-of} only:alpha.{left-of} only:alpha.{right-of} only:alpha.{last} only:{start} only:{end} "
    "only:{last} only:{next} only:{previous} on o =only =on @1 @99 %1 %99 $1 $99 @1.0 $1:1 $1:@1 $1:@1.%2 only:@0 :1 :1.1 .1 1.1 :alpha {marked} ~ "
    "{mouse} = {nonsense} only:none only:none.0 none none:0 none:0.0 : . :. only:. only:.1 one,only only:1:2 a.b.c".split(" ")) + """
select-pane -m -t only:alpha.1
display-message -p -t '~' '#{pane_id}'
display-message -p -t '{marked}' '#{pane_marked_set}'
select-window -t only:=alph
select-window -t only:al
kill-window -t only:{end}
list-windows -t only -F '#{window_name}'
""",
"capture": START + """
send-keys 'line one' Enter 'line two' Enter
~ 0.4
capture-pane -p
capture-pane -p -S 1 -E 2
capture-pane -p -S - -E -
capture-pane -p -S 3 -E 1
capture-pane -p -S bad
capture-pane -p -N -S 0 -E 0
capture-pane -p -J -S 0 -E 0
capture-pane -p -e -S 0 -E 0
capture-pane -p -T -S 0 -E 0
capture-pane -p -a
capture-pane -pq -a
capture-pane -p -P
capture-pane -S 0 -E 0 -b taken
show-buffer -b taken
capture-pane -p -t none
pipe-pane 'cat >FOLDER/piped'
display-message -p '#{pane_pipe}'
send-keys piped Enter
~ 0.4
pipe-pane
display-message -p '#{pane_pipe}'
run-shell 'cat FOLDER/piped'
pipe-pane -o 'cat >/dev/null'
pipe-pane -o 'cat >/dev/null'
display-message -p '#{pane_pipe}'
clear-history
display-message -p '#{history_size}'
""",
"aliases": START + """
new -d -s two cat ; neww -d cat ; splitw -d cat
lsp -a -F '#{pane_id}' ; lsw -a -F '#{window_id}' ; ls -F '#{session_id}'
renamew x ; display -p '#{window_name}'
rename two ; rename again
set -g status off \\; set -g status on
set -g @a 1 ; show -gv @a ; nonsense ; show -gv @a
show -gv @none ; display -p after
killw -t 0 ; lsw -F '#{window_index}'
set -g detach-on-destroy off
kill-ses -t two
start-server
start ; ls -F '#{session_name}'
info
lockc
locks
lock
suspendc
showmsgs -J
capturep -p -E 0
pipep ; deleteb ; clearhist
breakp ; breakp
""",
"grouped": START + f"""
new-session -d -t one -s two
new-session -d -t two -s three
new-window -d -t two -n made cat
list-windows -a -F '#{{session_name}}:#{{window_index}} #{{window_name}} #{{window_active}} #{{window_linked}}'
select-window -t two:1
list-windows -a -F '#{{session_name}}:#{{window_index}} #{{window_active}} #{{window_last_flag}}'
link-window -s one:0 -t two:7
move-window -s two:0 -t two:5
swap-window -s three:1 -t three:5
list-windows -a -F '#{{session_name}}:#{{window_index}} #{{window_id}} #{{window_active}}'
kill-window -t three:1
list-windows -a -F '#{{session_name}}:#{{window_index}} #{{window_id}} #{{window_active}}'
kill-session -t one
list-sessions -F '#{{session_name}} #{{session_group}} #{{session_group_size}} #{{session_group_list}} #{{session_group_attached}}'
rename-session -t two renamed
list-sessions -F '#{{session_name}} #{{session_group}}'
new-session -d -t renamed cat
kill-session -g -t three
list-sessions
kill-session -C -t renamed
""",
"exits": START + f"""
set -g remain-on-exit on
new-window -d -n fails 'exit 3'
new-window -d -n signal 'kill -9 $$'
~ 0.4
list-panes -a -F '#{{window_name}} #{{pane_dead}} #{{pane_dead_status}} #{{pane_dead_signal}}'
respawn-pane -t fails 'exit 4'
~ 0.4
list-panes -t fails -F '#{{pane_dead}} #{{pane_dead_status}} #{{pane_start_command}}'
respawn-window -t fails cat
list-panes -t fails -F '#{{pane_dead}} #{{pane_dead_status}} #{{pane_start_command}}'
set -g remain-on-exit failed
new-window -d -n good 'exit 0'
new-window -d -n bad 'exit 1'
~ 0.4
list-windows -F '#{{window_name}}'
set -g remain-on-exit off
split-window -W 'exit 6'
split-window -d -t one:0 'exit 0'
~ 0.4
list-panes -t one:0 {PANES}
new-session -d -s short 'sleep 0.2'
~ 0.6
list-sessions -F '#{{session_name}}'
< typed text
split-window -d -I -t one:0
~ 0.2
capture-pane -p -t one:0.1 -E 0
< more
display-message -I -t one:0.1
~ 0.2
capture-pane -p -t one:0.1 -E 1
split-window -d -t one:0 ''
list-panes -t one:0 -F '#{{pane_index}} #{{pane_pid}} #{{pane_dead}} #{{pane_tty}}' -f '#{{==:#{{pane_pid}},0}}'
""",
"formats": START + """
split-window -d -h cat
new-window -d -n other cat
display-message -p '#{S:#{session_name} }|#{W:#{window_index}#{window_flags} ,<#{window_index}> }|#{P:#{pane_index} ,<#{pane_index}> }'
display-message -p '#{session_windows} #{session_attached} #{session_many_attached} #{session_alerts} #{session_stack} #{session_marked}'
display-message -p '#{window_active} #{window_panes} #{window_cell_width} #{window_start_flag} #{window_end_flag} #{window_last_flag} #{window_stack_index}'
display-message -p '#{pane_at_top}#{pane_at_bottom}#{pane_at_left}#{pane_at_right} #{pane_left} #{pane_right} #{pane_top} #{pane_bottom} #{pane_last}'
display-message -p '#{pane_current_command} #{pane_mode} #{pane_in_mode} #{pane_synchronized} #{pane_tabs}'
display-message -p '#{cursor_x} #{cursor_y} #{cursor_flag} #{cursor_shape} #{alternate_on} #{scroll_region_upper} #{scroll_region_lower}'
display-message -p '#{client_name} #{client_width} #{client_session} #{client_termname} #{client_prefix}'
display-message -p '#{version} #{host_short} #{socket_path}' ; display-message -p '#{config_files}'
display-message -p '#{N/w:other} #{N/w:none} #{N/s:one} #{N/s:two}'
display-message -p '#{C:nothing} #{C/r:^$}'
display-message -p '#{e|+|:1,2} #{e|/|f|3:7,2} #{m:*o*,one} #{=2:session} #{p10:#{session_name}}| #{b:/a/b} #{d:/a/b} #{q:a b}'
display-message -p '#{?window_zoomed_flag,zoomed,#{?#{==:#{pane_index},0},first,other}}'
display-message -p '#{T:status-left}' ; display-message -p '#{E:@nothing}x'
display-message -p '#(echo job)'
~ 0.3
display-message -p '#(echo job)'
list-panes -a -F '#{pane_index} #{window_index} #{session_name} #{pane_active}#{window_active}'
list-windows -F '#{next_window_index} #{active_window_index} #{last_window_index} #{window_offset_x}'
list-panes -F '#{pane_width} #{pane_format} #{window_format} #{session_format}'
list-panes -F '#{line}'
set -g @loop '#{E:@loop}' ; display-message -p '#{E:@loop}'
""",
"modes": START + """
copy-mode
display-message -p '#{?#{==:#{session_name},one},yes,no} #{?pane_in_mode,#{?#{==:#{session_name},two},yes,no},out} #{?#{pane_in_mode},in,out}'
display-message -p '#{copy_cursor_x} #{copy_cursor_y} #{scroll_position} #{selection_present} #{selection_active} #{search_present} #{rectangle_toggle}'
display-message -p '#{?selection_start_x,set,unset} [#{copy_cursor_word}] [#{copy_cursor_line}] [#{nothing}] #{?nothing,yes,no}'
list-panes -F '#{pane_mode} #{pane_in_mode} #{scroll_position}' -f '#{==:#{pane_mode},copy-mode}'
send-keys -X begin-selection ; display-message -p '#{selection_present} #{selection_start_x},#{selection_start_y}'
send-keys -X cancel
display-message -p '#{pane_in_mode} [#{scroll_position}]'
""",
"access": START + """
set-option -g lock-command true
set-option -g default-command 'exec cat'
new-window -d
list-windows -F '#{window_index} #{pane_start_command}'
split-window -d -c /nonexistent cat
split-window -d -c '' cat
split-window -d -c '#{session_name}' cat
list-panes -F '#{pane_index} #{pane_start_path}'
new-window -d -c /tmp -n 'x#{session_name}' cat
display-message -p -t :2 '#{window_name} #{pane_start_path}'
new-window -d -e X=1 -e Y=2 -n env 'echo $X$Y$Z; exec cat'
set-environment Z three
new-window -d -n more 'echo $X$Y$Z; exec cat'
~ 0.3
capture-pane -p -t env -E 0
capture-pane -p -t more -E 0
new-window -d -n words echo one 'two  three'
new-window -d -n arguments sh -c 'echo "$1"; exec cat' sh 'a  b'
~ 0.3
capture-pane -p -t arguments -E 0
display-message -p -t arguments '#{pane_start_command}|#{pane_start_command_list}'
""",
}

class Side:
    def __init__(self, name, binary, folder):
        self.name, self.binary, self.folder, self.log, self.stdin = name, binary, folder, [], None
        os.makedirs(folder)
        self.env = {"PATH": "/usr/bin:/bin", "LC_CTYPE": "C.UTF-8", "HOME": folder, "TMUX_TMPDIR": folder, "TERM": "xterm-256color",
                    "SHELL": "/bin/sh"}
        # A build with checks writes what it finds here. Clients leave small things to exit(), as tmux does.
        self.env["ASAN_OPTIONS"] = self.env["UBSAN_OPTIONS"] = f"detect_leaks=0:log_path={folder}/check"

    def clean(self, text):
        """Without what may differ: names of files and terminals, times, process numbers and memory."""
        text = text.replace(self.folder, "FOLDER").replace(self.binary, "PROGRAM")
        text = re.sub(r"[A-Z][a-z]{2} [A-Z][a-z]{2} [ \d]\d \d\d:\d\d:\d\d \d{4}", "DATE", text)
        text = re.sub(r"\d\d:\d\d \d\d-[A-Z][a-z]{2}-\d\d", "DATE", text)
        text = re.sub(r"\bkmux\b", "tmux", text)
        text = re.sub(r"\bclient-\d+", "client-PID", re.sub(r"\b\d\d:\d\d: ", "TIME: ", text))
        text = re.sub(r", \d+ bytes\]", ", N bytes]", text) # the memory each program needs
        return re.sub(r"/dev/pts/\d+", "TTY", text)

    def step(self, line):
        if line.startswith("~ "): time.sleep(float(line[2:])); return
        if line.startswith("< "): self.stdin = line[2:] + "\n"; return
        words = shlex.split(line.replace("FOLDER", self.folder))
        try:
            r = subprocess.run([self.binary, "-f/dev/null", *words], env=self.env, cwd=self.folder, capture_output=True, text=True,
                               errors="replace", timeout=10, input=self.stdin or "")
            out, err, status = r.stdout, r.stderr, r.returncode
        except subprocess.TimeoutExpired: out, err, status = "", "", "TIMEOUT"
        self.stdin = None
        self.log += ["--- " + line] + self.clean("".join("out: " + l + "\n" for l in out.splitlines()) +
                                               "".join("err: " + l + "\n" for l in err.splitlines()) + f"status {status}").splitlines()

def main():
    reference, candidate, *names = sys.argv[1:]
    with open("/sys/class/dmi/id/product_name") as f:
        if f.read().strip() != "BashOS-Disposable": sys.exit("compare_commands.py: only in the test VM")
    root = tempfile.mkdtemp(prefix="cmd."); names = names or list(GROUPS)
    def one(job):
        name, (side, binary) = job; s = Side(side, binary, f"{root}/{name}-{side}")
        for line in GROUPS[name].splitlines():
            if line.strip(): s.step(line)
        subprocess.run([binary, "kill-server"], env=s.env, capture_output=True, timeout=10); time.sleep(0.2)
        for name in sorted(os.listdir(s.folder)):
            if name.startswith("check."):
                with open(f"{s.folder}/{name}", errors="replace") as f: s.log += ["--- memory check"] + f.read().splitlines()[:40]
        return s.log
    jobs = [(name, side) for name in names for side in (("tmux", reference), ("kmux", candidate))]
    # Each has a server and a folder of its own.
    with ThreadPoolExecutor(8) as pool: logs = dict(zip(((n, s[0]) for n, s in jobs), pool.map(one, jobs)))
    different = 0
    for name in names:
        both = logs[name, "tmux"], logs[name, "kmux"]; steps = sum(l.startswith("--- ") for l in both[0])
        diff = list(difflib.unified_diff(*both, "tmux", "kmux", lineterm="", n=1)); different += bool(diff)
        print(f"{'DIFFERENT' if diff else 'SAME'} {name}: {steps} steps")
        if diff: print("\n".join("    " + l for l in diff[:160]))
    print(f"groups the same: {len(names) - different}, different: {different}")
    return bool(different)
if __name__ == "__main__": sys.exit(main())

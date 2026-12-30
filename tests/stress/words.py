# SPDX-License-Identifier: MIT
"""What random commands are made of: values for each kind of argument, good and bad ones."""

NUMBERS = ["0", "1", "-1", "2", "3", "5", "7", "10", "23", "24", "40", "79", "80", "81", "200", "1000", "9999", "10000", "10001", "65535", "65536",
           "2147483647", "2147483648", "-2147483648", "4294967295", "4294967296", "99999999999999999999", "", "x", "1x", "50%", "0%", "100%", "101%", "-5%", "+1", "+5", " 3"]
SIZES = ["1", "2", "3", "5", "10", "20", "40", "60", "80", "120", "200", "300", "0", "-1", "50%", "10%", "100%", "150%", "x", ""]
SESSIONS = ["s0", "s1", "s2", "s3", "s4", "=s1", "s*", "$0", "$1", "$2", "$5", "$99", "", "nosuch", "s1:", "=", ":", "s", "-", "\u6f22"]
WINDOWS = [":0", ":1", ":2", ":3", ":5", "s0:0", "s1:1", "s2:2", "s3:", "@0", "@1", "@2", "@3", "@5", "@8", "@13", "@999", ":+", ":-", ":!", ":^", ":$", ":+2", ":-7", "s0:+",
           "{start}", "{end}", "{last}", "{next}", "{previous}", "nosuch", "s1:nosuch", ":999", ":-1", "", "=", "{mouse}", "{marked}", "~", ":sh", "a:b:c"]
PANES = ["%0", "%1", "%2", "%3", "%4", "%5", "%6", "%8", "%10", "%13", "%17", "%21", "%30", "%999", ".0", ".1", ".2", ".3", ".+", ".-", ".!", ":.+", ":0.0", ":1.1", "s0:0.0", "s1:0.1",
         "{last}", "{next}", "{previous}", "{top}", "{bottom}", "{left}", "{right}", "{top-left}", "{bottom-right}", "{up-of}", "{down-of}", "{left-of}", "{right-of}",
         "{active}", "{mouse}", "=", "{marked}", "~", "", "nosuch", "s1:0.99", "%", "%x", "@1", "$1", "{"]
FORMATS = ["#{pane_id}", "#{session_name}:#{window_index}.#{pane_index} #{pane_width}x#{pane_height}", "#{?pane_active,yes,no}", "#{E:status-left}", "#{T:status-right}", "#{",
           "#{E:#{E:#{E:status-format[0]}}}", "#{S:#{W:#{P:#{pane_id} }}}", "#{W:#{E:window-status-format},#{E:window-status-current-format}}", "#{=5:pane_title}", "#{=-5:pane_title}",
           "#{p200:pane_id}", "#{p-2000000000:pane_id}", "#{n:window_layout}", "#{s/a/b/:window_name}", "#{s/(.*)/\\1\\1\\2/:pane_title}", "#{m/r:[a-z,#{pane_title}}", "#{e|/|:1,0}", "#{e|%|f|99:5,0}",
           "#{e|*|:9223372036854775807,2}", "#{||:1,#{&&:0,x}}", "#[fg=red]#[bg=colour300]#{l:#{}}", "#(echo job)", "#(exit 3)", "#(yes | head -c 100000)", "#{a:300}", "#{a:-1}", "#{t/f/%Y:window_activity}",
           "#{t/p:start_time}", "#{q:pane_title}", "#{q/h:pane_title}", "#{b:pane_current_path}", "#{d:pane_current_path}", "#{C:a}", "#{C/r:.*}", "#{C/ri:(}", "#{N/w:x}", "#{N/s:s1}", "#{w:pane_title}", "#{c:red}",
           "#{R:ab,99999999}", "#{R:ab,3}", "#{=/5/...:pane_title}", "#{I:x}", "#{L:#{client_name}}", "#{T;=/5:status-left}", "#[align=centre]#[range=window|1]x#[norange]#[list=on]y#[list=focus]z#[nolist]",
           "", "#", "##", "#{}", "#{?}", "#{?,}", "#{?a,b}", "%Y %H:%M:%S %", "\u6f22\u5b57" * 30, "e\u0301" * 40, "x" * 3000, "#{?" * 200, "#{E:@loop}", "#{pane_in_mode}#{pane_mode}#{scroll_position}#{copy_cursor_x}", "1", "0"]
STYLES = ["default", "none", "fg=red", "bg=colour200", "fg=#ff00aa,bg=#010203,bold,italics", "bold,underscore,curly-underscore,us=red", "fg=", "=", "fg=nosuch", ",,,", "reverse,blink,dim,hidden,strikethrough,overline",
          "align=right", "width=5", "width=200%", "pad=3", "width=0,pad=0", "width=65535,pad=65535", "fg=#{?pane_active,red,blue}", "#{", "fill=red", "list=on", "range=left", "push-default", "dim=50", "dim=1000", "fg=themered", "ignore", "x" * 500]
TEXTS = ["hello", "", " ", "a b c", "\u6f22\u5b57", "e\u0301\u0301\u0301", "\U0001f469\u200d\U0001f469\u200d\U0001f467", "x" * 5000, "\t", "a\nb", "-", "--", ";", "'", '"', "\\", "#{pane_id}", "~", "$HOME", "{", "}", "%0", "\x7f", "\u200b", "s7", "s8", "name:with.dots"]
KEYS = ["a", "x", "q", "y", "n", "j", "k", "/", "?", ":", "0", "9", "Enter", "Escape", "Space", "Tab", "BTab", "BSpace", "Up", "Down", "Left", "Right", "Home", "End", "PPage", "NPage", "DC", "IC", "F1", "F12", "C-a", "C-b", "C-c", "C-d", "C-z", "C-Space",
        "M-a", "M-Enter", "C-M-x", "S-Up", "C-S-Left", "C-", "M-", "Nosuch", "", "\u6f22", "User0", "User99", "Any", "MouseDown1Pane", "MouseDrag1Pane", "MouseUp1Status", "WheelUpPane", "WheelDownStatus", "DoubleClick1Pane", "FocusIn", "0x41", "0x110000", "None", "KP0", "KPEnter"]
TABLES = ["root", "prefix", "copy-mode", "copy-mode-vi", "mine", "nosuch", ""]
# D is the folder of the round with the files of data.py, K the program under test.
SHELL = ["cat", "cat", "exec cat", "sh", "true", "exit 3", "cat $D/0", "cat $D/1; exec cat", "cat $D/2; exec cat", "cat $D/3; sleep 0.2", "cat $D/4; exec cat", "while :; do cat $D/5; done", "while :; do cat $D/6; sleep 0.05; done",
         "yes", "yes | head -c 3000000", "sleep 100", "stty raw -echo; cat", "stty raw -echo; exec cat $D/7 -", "/nosuch", "", "printf '\\033[?1049h\\033[?1003;1006h'; exec cat", "printf '\\033[?2026hhalf'; exec cat",
         "read a; echo $a; exit 1", "trap '' INT; exec cat", "kill -KILL $$", "kill -STOP $$; exec cat", "exec sleep 0.3", "sleep 0.1; exit 7", "printf '\\033]52;c;?\\007\\033]10;?\\007\\033[c\\033[>q\\033[6n'; exec cat",
         "$K kill-pane; sleep 9", "$K split-window; exec cat", "$K kill-session", "$K new-window cat; exec cat", "$K swap-pane -U; exec cat", "$K detach-client -a; exec cat", "$K rename-window x; $K respawn-pane -k cat", "$K attach -t s0; exec cat"]
JOBS = ["for w in $($K list-windows -a -F '#{window_layout}'); do $K select-layout $w; done", "$K list-keys | $K source-file -", "$K show-options -gA | head -50 | sed s/^/set/ | $K source-file -", "$K display-message -a -p", "$K load-buffer - <$D/1; $K paste-buffer; $K save-buffer - | wc", "true", "echo job", "exit 3", "sleep 0.2", "echo a; echo b >&2; exit 1", "yes | head -c 200000", "cat $D/1", "/nosuch", "", "$K kill-pane", "$K list-panes -a", "kill -KILL $$", "sleep 2", "cat"]
LAYOUTS = ["even-horizontal", "even-vertical", "main-horizontal", "main-horizontal-mirrored", "main-vertical", "main-vertical-mirrored", "tiled", "nosuch", "", "b25d,80x24,0,0,0", "bb62,159x48,0,0{79x48,0,0,79x48,80,0}",
           "0000,80x24,0,0,1", "9d3b,1x1,0,0,0", "x" * 300, "{" * 200, "[]"]
FILES = ["$D/0", "$D/1", "$D/2", "$D/conf", "$D", "/dev/null", "/nosuch/x", "", "-", "$D/out", "/dev/full"]
WORDS = ["on", "off", "0", "1", "2", "3", "4", "5", "both", "top", "bottom", "left", "right", "centre", "single", "double", "heavy", "simple", "rounded", "padded", "none", "number", "spaces", "any", "current", "other", "always", "external",
         "largest", "smallest", "manual", "latest", "vi", "emacs", "failed", "failed-key", "key", "no-detached", "previous", "next", "keep-last", "keep-group", "modal", "auto-hide", "arrows", "colour", "blinking-bar", "block", "absolute", "relative",
         "absolute-centre", "hybrid", "top-floating", "bottom-floating", "buffer", "request", "xterm", "csi-u", "red", "12", "24", "detect", "dark", "light", "C-a", "None", "\u2502", "\u6f22", "U+1F600=2", "U+3b1-U+3b9=2", "xterm*:RGB:hyperlinks", "a[0]", "/bin/sh", "/bin/cat"]
ORDERS = ["name", "index", "time", "size", "activity", "creation", "order", "key", "modifier", "nosuch", ""]
COPY = """append-selection append-selection-and-cancel back-to-indentation begin-selection bottom-line cancel clear-selection copy-end-of-line copy-end-of-line-and-cancel copy-pipe-end-of-line
copy-line copy-line-and-cancel copy-pipe-line copy-pipe-no-clear copy-pipe copy-pipe-and-cancel copy-selection-no-clear copy-selection copy-selection-and-cancel cursor-down cursor-down-and-cancel cursor-left cursor-right
cursor-up cursor-centre-vertical cursor-centre-horizontal end-of-line goto-line halfpage-down halfpage-down-and-cancel halfpage-up history-bottom history-top jump-again jump-backward jump-forward jump-reverse
jump-to-backward jump-to-forward jump-to-mark line-numbers-on line-numbers-toggle next-prompt previous-prompt middle-line next-matching-bracket next-paragraph next-space next-space-end next-word next-word-end other-end
page-down page-down-and-cancel page-up pipe-no-clear pipe pipe-and-cancel previous-matching-bracket previous-paragraph previous-space previous-word recentre-top-bottom rectangle-on rectangle-off rectangle-toggle refresh-on
refresh-off refresh-now refresh-toggle scroll-bottom scroll-down scroll-down-and-cancel scroll-exit-on scroll-exit-off scroll-exit-toggle scroll-middle scroll-to-mouse scroll-top scroll-up search-again search-backward
search-backward-text search-backward-incremental search-forward search-forward-text search-forward-incremental search-reverse select-line select-word selection-mode set-mark start-of-line stop-selection toggle-position top-line""".split()

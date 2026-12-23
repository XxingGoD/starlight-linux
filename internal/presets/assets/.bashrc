[[ $- == *i* ]] || return

HISTCONTROL=ignoreboth
HISTSIZE=1000
HISTFILESIZE=2000
shopt -s histappend checkwinsize
PS1='\u@\h:\w\$ '
if [[ -r /usr/share/bash-completion/bash_completion && -z ${BASH_COMPLETION_VERSINFO+x} ]]; then
    source /usr/share/bash-completion/bash_completion
fi

_starlight_bin=${XDG_BIN_HOME:-$HOME/.local/bin}
if [[ $_starlight_bin == /* && -d $_starlight_bin && :$PATH: != *":$_starlight_bin:"* ]]; then
    export PATH="$_starlight_bin:$PATH"
fi
unset _starlight_bin
if command -v starlight >/dev/null; then
    _starlight_path=$(starlight path --shell sh) && eval "$_starlight_path"
    unset _starlight_path
fi

_starlight_pwn=${XDG_CONFIG_HOME:-$HOME/.config}/pwn/env.sh
if [[ -r $_starlight_pwn ]]; then . "$_starlight_pwn"; fi
unset _starlight_pwn

if command -v eza >/dev/null; then
    alias ls='eza --icons=auto'
    alias lt='eza --icons=auto --tree'
else
    alias ls='ls --color=auto'
fi
alias ll='ls -lh'
alias la='ls -A'
alias grep='grep --color=auto'
command -v fastfetch >/dev/null && alias fa='fastfetch'
if command -v zoxide >/dev/null; then
    eval "$(zoxide init bash)"
fi
if command -v starship >/dev/null; then
    _starlight_dir=${XDG_CONFIG_HOME:-$HOME/.config}
    if [[ -z ${STARSHIP_CONFIG+x} && ! -e $_starlight_dir/starship.toml && -r $_starlight_dir/starship-lite.toml ]]; then
        export STARSHIP_CONFIG="$_starlight_dir/starship-lite.toml"
    fi
    unset _starlight_dir
    eval "$(starship init bash)"
fi

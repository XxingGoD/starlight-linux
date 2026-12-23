# Optional PWN environment auto-loaded by Starlight shell configuration.
# Only adds the local tool directories when they exist.
for _starlight_pwn_dir in "$HOME/CtfTools/scripts" "$HOME/CtfTools/libc-database"; do
    if [ -d "$_starlight_pwn_dir" ]; then
        case ":$PATH:" in
            *":$_starlight_pwn_dir:"*) ;;
            *) PATH="$_starlight_pwn_dir:$PATH" ;;
        esac
    fi
done
unset _starlight_pwn_dir
if [ -d "$HOME/XG/PWN/kernel" ]; then
    case ":${C_INCLUDE_PATH:-}:" in
        *":$HOME/XG/PWN/kernel:"*) ;;
        *) C_INCLUDE_PATH="$HOME/XG/PWN/kernel${C_INCLUDE_PATH:+:$C_INCLUDE_PATH}"; export C_INCLUDE_PATH ;;
    esac
fi

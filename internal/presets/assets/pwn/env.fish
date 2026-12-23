# Optional PWN environment auto-loaded by Starlight fish configuration.
# Only adds the local tool directories when they exist.
for dir in $HOME/CtfTools/scripts $HOME/CtfTools/libc-database
    if test -d "$dir"
        fish_add_path --path --append "$dir"
    end
end
if test -d "$HOME/XG/PWN/kernel"
    contains -- "$HOME/XG/PWN/kernel" $C_INCLUDE_PATH
    or set -gx C_INCLUDE_PATH "$HOME/XG/PWN/kernel" $C_INCLUDE_PATH
end

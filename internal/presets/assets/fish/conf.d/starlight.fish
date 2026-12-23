status is-interactive; or return
if set -q XDG_BIN_HOME; and string match -q '/*' -- "$XDG_BIN_HOME"
    fish_add_path --path --move "$XDG_BIN_HOME"
else
    fish_add_path --path --move ~/.local/bin
end
if command -q starlight
    set -l init (starlight path --shell fish | string collect)
    and eval "$init"
end

# conf.d runs before config.fish initializes Starship.
if not set -q STARSHIP_CONFIG
    set -l dir "$XDG_CONFIG_HOME"
    test -n "$dir"; or set dir ~/.config
    if not test -e "$dir/starship.toml"; and test -r "$dir/starship-lite.toml"
        set -gx STARSHIP_CONFIG "$dir/starship-lite.toml"
    end
end
abbr --add ll 'ls -lh'
abbr --add la 'ls -A'

if command -q fastfetch
    function f --description '随机预览本地图片，也可指定图片文件'
        set -l image $argv[1]
        if test (count $argv) -eq 0
            set -l dir "$HOME/Pictures/Wallpapers"
            if set -q STARLIGHT_WALLPAPERS
                set dir "$STARLIGHT_WALLPAPERS"
            end
            set -l images $dir/*.{jpg,jpeg,png,webp}
            if test (count $images) -eq 0
                command fastfetch
                return $status
            end
            set image (random choice $images)
        end
        if not test -f "$image"
            echo "找不到图片：$image" >&2
            return 1
        end
        command fastfetch --logo "$image"
    end
end
if command -q starlight
    function 安装 --description '先查看 Starlight 安装计划，确认后执行'
        command starlight install $argv
    end
    function 路径检查 --description '列出 PATH 内的命令冲突与失效链接'
        command starlight doctor $argv
    end
end
if command -q sl; and command -q lolcat
    function sl
        command sl $argv | command lolcat
    end
end
if command -q random-anime-wallpaper-dms
    function raw
        command random-anime-wallpaper-dms $argv
    end
end

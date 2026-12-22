// Package presets prepares private working copies; only deploy changes live configs.
package presets

import (
	"archive/zip"
	"bytes"
	"context"
	"embed"
	"fmt"
	"io"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"text/template"

	"github.com/XxingGoD/starlight-linux/internal/deploy"
)

//go:generate sh generate.sh

//go:embed nvim.zip
var nvim []byte

//go:embed yazi.zip
var yazi []byte

//go:embed assets
var assets embed.FS

type preset struct {
	name, path string
	bundle     []byte
}

var catalog = []preset{
	{"fish", "fish/config.fish", nil},
	{"starship", "starship.toml", nil},
	{"kitty", "kitty/kitty.conf", nil},
	{"tmux", "tmux/tmux.conf", nil},
	{"yazi", "yazi", yazi},
	{"neovim", "nvim", nvim},
}

func Names() []string {
	names := make([]string, len(catalog))
	for i, p := range catalog {
		names[i] = p.name
	}
	return names
}

func selectPresets(names []string) ([]preset, error) {
	selected := make([]preset, 0, len(names))
	seen := make(map[string]bool)
	for _, name := range names {
		if seen[name] {
			return nil, fmt.Errorf("重复的配置项：%q", name)
		}
		for _, p := range catalog {
			if p.name == name {
				selected = append(selected, p)
				seen[name] = true
				break
			}
		}
		if !seen[name] {
			return nil, fmt.Errorf("未知配置项：%q", name)
		}
	}
	return selected, nil
}

func Targets(names []string) ([]string, error) {
	selected, err := selectPresets(names)
	if err != nil {
		return nil, err
	}
	return targets(selected)
}

func targets(selected []preset) ([]string, error) {
	config, err := os.UserConfigDir()
	if err != nil {
		return nil, fmt.Errorf("无法确定用户配置目录：%w", err)
	}
	if !filepath.IsAbs(config) {
		return nil, fmt.Errorf("用户配置目录必须是绝对路径：%q", config)
	}
	paths := make([]string, len(selected))
	for i, p := range selected {
		paths[i] = filepath.Join(config, p.path)
		// tmux checks ~/.tmux.conf first. On a Stow installation the XDG
		// directory itself can be linked; never write through it into a checkout.
		if p.name == "tmux" {
			home, err := os.UserHomeDir()
			if err != nil {
				return nil, err
			}
			if config == filepath.Join(home, ".config") {
				legacy := filepath.Join(home, ".tmux.conf")
				_, legacyErr := os.Lstat(legacy)
				parent, _ := os.Lstat(filepath.Dir(paths[i]))
				if legacyErr == nil || (parent != nil && parent.Mode()&os.ModeSymlink != 0) {
					paths[i] = legacy
				}
			}
		}
	}
	return paths, nil
}

// Prepare never reuses a previous source tree: linked configs can contain edits,
// generated lockfiles and user state. Failed preparation leaves no partial tree.
func Prepare(ctx context.Context, dataDir string, names []string) ([]deploy.Entry, error) {
	if !filepath.IsAbs(dataDir) {
		return nil, fmt.Errorf("配置源目录必须是绝对路径：%q", dataDir)
	}
	selected, err := selectPresets(names)
	if err != nil || len(selected) == 0 {
		return nil, err
	}
	dest, err := targets(selected)
	if err != nil {
		return nil, err
	}
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	if err := os.MkdirAll(dataDir, 0700); err != nil {
		return nil, err
	}
	root, err := os.MkdirTemp(dataDir, "v0.4-*")
	if err != nil {
		return nil, err
	}
	entries := make([]deploy.Entry, 0, len(selected))
	for i, p := range selected {
		src := filepath.Join(root, p.path)
		if err := p.write(ctx, src); err != nil {
			os.RemoveAll(root)
			return nil, fmt.Errorf("准备 %s 配置：%w", p.name, err)
		}
		entries = append(entries, deploy.Entry{Source: src, Target: dest[i]})
	}
	return entries, nil
}

func (p preset) write(ctx context.Context, dest string) error {
	base := "assets/" + p.path
	if p.bundle == nil {
		return writeFile(assets, base+".tmpl", dest, 0600)
	}
	archive, err := zip.NewReader(bytes.NewReader(p.bundle), int64(len(p.bundle)))
	if err != nil {
		return err
	}
	if err := writeTree(ctx, archive, dest); err != nil {
		return err
	}
	overlay, err := fs.Sub(assets, base)
	if err != nil {
		return err
	}
	return writeTree(ctx, overlay, dest)
}

// Both embedded filesystems expose only valid relative paths. Never follow links
// or overwrite a member: the archive and the portable overlay must be disjoint.
func writeTree(ctx context.Context, src fs.FS, dest string) error {
	return fs.WalkDir(src, ".", func(name string, d fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if err := ctx.Err(); err != nil || d.IsDir() {
			return err
		}
		if !d.Type().IsRegular() {
			return fmt.Errorf("配置包中含有非普通文件：%q", name)
		}
		mode := fs.FileMode(0600)
		if name == "scripts/install.sh" {
			mode = 0700
		}
		return writeFile(src, name, filepath.Join(dest, strings.TrimSuffix(name, ".tmpl")), mode)
	})
}

var funcs = template.FuncMap{
	"installed": func(command string) bool {
		_, err := exec.LookPath(command)
		return err == nil
	},
}

func writeFile(src fs.FS, name, dest string, mode fs.FileMode) error {
	if err := os.MkdirAll(filepath.Dir(dest), 0700); err != nil {
		return err
	}
	out, err := os.OpenFile(dest, os.O_WRONLY|os.O_CREATE|os.O_EXCL, mode)
	if err != nil {
		return err
	}
	if strings.HasSuffix(name, ".tmpl") {
		var t *template.Template
		t, err = template.New(filepath.Base(name)).Funcs(funcs).ParseFS(src, name)
		if err == nil {
			err = t.Execute(out, struct{ UID int }{os.Getuid()})
		}
	} else {
		var in fs.File
		in, err = src.Open(name)
		if err == nil {
			_, err = io.Copy(out, in)
			in.Close()
		}
	}
	if closeErr := out.Close(); err == nil {
		err = closeErr
	}
	return err
}

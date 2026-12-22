package main

import (
	"context"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"syscall"

	"github.com/XxingGoD/starlight-linux/internal/packages"
	"github.com/XxingGoD/starlight-linux/internal/presets"
	"github.com/XxingGoD/starlight-linux/internal/ui"
	"github.com/pelletier/go-toml/v2"
)

type manifest struct {
	Packages, Configs []string
	Mode              string
	Bootstrap         bool
	Dotfiles          []localFile
}

type localFile struct {
	Source, Target string
	Template       bool
}

func readManifest(path string) (manifest, error) {
	var m manifest
	f, err := os.Open(path)
	if err != nil {
		return m, err
	}
	defer f.Close()
	if err := toml.NewDecoder(f).DisallowUnknownFields().Decode(&m); err != nil {
		return m, fmt.Errorf("读取清单：%w", err)
	}
	base, err := filepath.Abs(filepath.Dir(path))
	if err != nil {
		return m, err
	}
	cfg, err := os.UserConfigDir()
	if err != nil {
		return m, err
	}
	for i, d := range m.Dotfiles {
		if d.Source == "" || !filepath.IsLocal(d.Target) || filepath.Clean(d.Target) == "." {
			return m, fmt.Errorf("dotfiles 需要 source 和相对于配置目录的 target：%q", d.Target)
		}
		if !filepath.IsAbs(d.Source) {
			d.Source = filepath.Join(base, d.Source)
		}
		d.Target = filepath.Join(cfg, d.Target)
		info, err := os.Stat(d.Source)
		if err != nil {
			return m, err
		}
		if d.Template && !info.Mode().IsRegular() {
			return m, fmt.Errorf("模板必须是普通文件：%s", d.Source)
		}
		m.Dotfiles[i] = d
	}
	return m, nil
}

func profile(id string) (ui.Selection, error) {
	if id == "" {
		return ui.Selection{}, nil
	}
	s := ui.Selection{Packages: []string{"git", "curl", "unzip", "jq", "rg", "fd", "fzf"}}
	switch id {
	case "minimal":
		return s, nil
	case "terminal", "personal":
		s.Configs = []string{"fish", "starship", "tmux", "yazi"}
		s.Packages = append(s.Packages, "bat", "eza", "zoxide", "lazygit", "duckdb", "file")
		if id == "personal" {
			s.Configs = presets.Names()
		}
		s.Packages = append(s.Packages, s.Configs...)
		return s, nil
	default:
		return ui.Selection{}, fmt.Errorf("未知预设：%s", id)
	}
}

func pick(sys system, items []packages.Item, configs []string) (ui.Selection, error) {
	if !interactive() {
		return ui.Selection{}, fmt.Errorf("向导需要交互终端，请指定软件、配置或 --profile")
	}
	options := make([]ui.Option, 0, len(items))
	for _, p := range items {
		options = append(options, ui.Option{ID: p.ID, Category: p.Category, Name: p.Name, Description: p.Description, Installed: p.Installed()})
	}
	return ui.Choose(sys.String(), options, configs, ui.Selection{}, colors())
}

func setup(ctx context.Context, sys system, name string, o options, args []string) error {
	oldPath := os.Getenv("PATH")
	if err := addBin(sys.bin); err != nil {
		return err
	}
	all, err := packages.Catalog()
	if err != nil {
		return err
	}
	if o.oneClick {
		if o.profile != "" || o.category != "" || len(args)+len(o.configs) > 0 {
			return fmt.Errorf("--one-click 不与其他选择条件混用")
		}
		o.profile = "personal"
		o.yes = true
		o.bootstrap = true
	}
	sel, err := profile(o.profile)
	if err != nil {
		return err
	}
	for _, id := range o.configs {
		if !slices.Contains(sel.Configs, id) {
			sel.Configs = append(sel.Configs, id)
		}
	}
	var local []localFile
	switch name {
	case "config":
		sel.Configs = args
	case "apply":
		m, err := readManifest(args[0])
		if err != nil {
			return err
		}
		sel = ui.Selection{Packages: m.Packages, Configs: m.Configs}
		o.mode = m.Mode
		o.bootstrap = m.Bootstrap
		local = m.Dotfiles
		if len(local)+len(sel.Packages)+len(sel.Configs) == 0 {
			return fmt.Errorf("清单没有选择任何软件或配置")
		}
	default:
		sel.Packages = append(sel.Packages, args...)
	}
	if o.mode == "" {
		o.mode = "link"
	}
	if o.mode != "link" && o.mode != "copy" {
		return fmt.Errorf("--mode 必须为 link 或 copy")
	}
	items, err := filter(all, o.category, "")
	if err != nil {
		return err
	}
	if o.category != "" {
		if len(sel.Packages)+len(sel.Configs) > 0 {
			return fmt.Errorf("--category 不能同时指定预设、软件或配置")
		}
		if name == "plan" {
			for _, p := range items {
				sel.Packages = append(sel.Packages, p.ID)
			}
		}
	}
	if len(sel.Packages)+len(sel.Configs)+len(local) == 0 {
		if name == "plan" {
			return fmt.Errorf("请指定 --profile、--category、--configs 或软件 ID")
		}
		configs := presets.Names()
		if name == "apps" || o.category != "" {
			configs = nil
		}
		if name == "config" {
			items = nil
		}
		sel, err = pick(sys, items, configs)
		if err != nil {
			return err
		}
		if len(sel.Packages)+len(sel.Configs) == 0 {
			return nil
		}
	}
	if o.bootstrap && !slices.Contains(sel.Configs, "neovim") {
		return fmt.Errorf("--bootstrap 需要选中 neovim 配置")
	}
	targets, err := presets.Targets(sel.Configs)
	if err != nil {
		return err
	}
	for _, d := range local {
		targets = append(targets, d.Target)
	}
	if err := validate(sys, targets, local); err != nil {
		return err
	}
	steps, err := packages.Plan(all, sys.distro, sel.Packages)
	if err != nil {
		return err
	}
	fmt.Println(ui.Banner(width(), colors()))
	fmt.Printf("\n  %s\n\n", sys)
	pending := false
	for _, s := range steps {
		mark := "✓"
		if !s.Installed {
			mark = "+"
			pending = true
		}
		fmt.Printf("  %s %-15s %s\n", mark, s.Item.ID, s.Source)
	}
	for _, path := range targets {
		status := "新增"
		if _, err := os.Lstat(path); err == nil {
			status = "已有 · 变更前备份"
		} else if !os.IsNotExist(err) {
			return err
		}
		fmt.Printf("  %s  %s  [%s]\n", o.mode, path, status)
	}
	if pending {
		fmt.Println("  系统包可能需要 sudo；官方发行包校验后安装到", sys.bin)
	}
	if o.bootstrap {
		fmt.Println("  Neovim 完整初始化：系统依赖、Node、Go、Java、clice、Lazy、Tree-sitter、Mason（联网，可能需要 sudo）")
	}
	if o.dry {
		fmt.Println("\n  仅预览 · 未执行安装或部署。")
		return nil
	}
	if !pending && !o.bootstrap && len(targets) == 0 {
		fmt.Println("  已满足所选的软件要求。")
		return nil
	}
	ok, err := confirm(o.yes)
	if err != nil || !ok {
		return err
	}
	return locked(sys.state, func() error {
		progress := newProgress(pending, o.bootstrap, len(targets) > 0)
		if pending {
			progress("安装软件及依赖")
			if err := packages.Install(ctx, sys.distro, steps, downloadStatus); err != nil {
				return err
			}
		}
		if len(targets) > 0 {
			progress("准备配置")
			if err := configure(ctx, sys, sel.Configs, local, o, progress); err != nil {
				return err
			}
		}
		progress("完成")
		if (pending || o.bootstrap) && !slices.Contains(filepath.SplitList(oldPath), sys.bin) {
			fmt.Println("  请将以下目录放在 PATH 首位：", sys.bin)
		}
		return nil
	})
}

func locked(dir string, fn func() error) error {
	if err := os.MkdirAll(dir, 0700); err != nil {
		return err
	}
	f, err := os.Open(dir)
	if err != nil {
		return err
	}
	defer f.Close()
	if err = syscall.Flock(int(f.Fd()), syscall.LOCK_EX|syscall.LOCK_NB); err != nil {
		return fmt.Errorf("无法获取 Starlight 操作锁：%w", err)
	}
	return fn()
}

func bootstrap(ctx context.Context, source string) error {
	// Stage the upstream installer independently: it must not switch the live
	// config before the shared transaction has prepared all replacements.
	tmp, err := os.MkdirTemp("", "starlight-nvim-*")
	if err != nil {
		return err
	}
	defer os.RemoveAll(tmp)
	cmd := exec.CommandContext(ctx, "bash", filepath.Join(source, "scripts", "install.sh"), "--one-click", "--target", filepath.Join(tmp, "nvim"))
	cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
	if err := cmd.Run(); err != nil {
		return fmt.Errorf("Neovim 初始化失败，配置尚未切换：%w", err)
	}
	return nil
}

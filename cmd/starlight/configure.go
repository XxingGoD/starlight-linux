package main

import (
	"context"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"text/template"

	"github.com/XxingGoD/starlight-linux/internal/deploy"
	"github.com/XxingGoD/starlight-linux/internal/presets"
)

func overlaps(a, b string) bool {
	return a == b || strings.HasPrefix(a, b+"/") || strings.HasPrefix(b, a+"/")
}

func validate(sys system, targets []string, files []localFile) error {
	for i, t := range targets {
		for _, prev := range targets[:i] {
			if overlaps(prev, t) {
				return fmt.Errorf("配置目标重叠：%s 与 %s", prev, t)
			}
		}
		for _, root := range []string{sys.state, sys.data, sys.bin} {
			if overlaps(root, t) {
				return fmt.Errorf("配置目标与管理目录重叠：%s", t)
			}
		}
		for _, file := range files {
			if overlaps(t, filepath.Clean(file.Source)) {
				return fmt.Errorf("源目录与配置目标重叠：%s", t)
			}
		}
		for p := filepath.Dir(t); p != "/"; p = filepath.Dir(p) {
			info, err := os.Lstat(p)
			if os.IsNotExist(err) {
				continue
			}
			if err != nil {
				return err
			}
			if !info.IsDir() {
				return fmt.Errorf("目标父目录为软链接或非目录，拒绝穿透：%s", p)
			}
		}
	}
	return nil
}

func render(s system, d localFile, out string) error {
	t, err := template.New(filepath.Base(d.Source)).Option("missingkey=error").ParseFiles(d.Source)
	if err != nil {
		return err
	}
	f, err := os.OpenFile(out, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
	if err != nil {
		return err
	}
	home, _ := os.UserHomeDir()
	err = t.Execute(f, map[string]any{"Home": home, "UID": os.Getuid(), "Distro": s.distro, "Arch": s.arch, "Bin": s.bin})
	closeErr := f.Close()
	if err != nil {
		return err
	}
	return closeErr
}

func configure(ctx context.Context, sys system, names []string, local []localFile, o options, progress func(string)) error {
	if err := os.MkdirAll(sys.data, 0700); err != nil {
		return err
	}
	stage, err := os.MkdirTemp(sys.data, "preset-")
	if err != nil {
		return err
	}
	keep := false
	defer func() {
		if !keep {
			os.RemoveAll(stage)
		}
	}()
	entries, err := presets.Prepare(ctx, stage, names)
	if err != nil {
		return err
	}
	if o.bootstrap {
		for i, name := range names {
			if name == "neovim" {
				progress("初始化 Neovim")
				if err := bootstrap(ctx, entries[i].Source); err != nil {
					return err
				}
			}
		}
	}
	for i, file := range local {
		src := file.Source
		if file.Template {
			src = filepath.Join(stage, fmt.Sprintf("custom-%d", i))
			if err := render(sys, file, src); err != nil {
				return err
			}
		}
		entries = append(entries, deploy.Entry{Source: src, Target: file.Target})
	}
	if err := ctx.Err(); err != nil {
		return err
	}
	progress("备份并切换配置")
	if o.mode == "link" {
		for i, e := range entries {
			if strings.HasPrefix(e.Source, stage+"/") {
				if prev := e.MatchingLink(sys.data); prev != "" {
					entries[i].Source = prev
				}
			}
		}
	}
	id, err := deploy.Apply(sys.state, entries, o.mode)
	if err != nil {
		return err
	}
	if id == "" {
		fmt.Println("  配置无变化，未创建备份。")
		return nil
	}
	if o.mode == "link" {
		for _, e := range entries {
			if strings.HasPrefix(e.Source, stage+"/") {
				keep = true
				break
			}
		}
	}
	fmt.Printf("  恢复命令：starlight restore %s\n", id)
	return nil
}

func newProgress(install, init, configs bool) func(string) {
	total, done := 0, 0
	if install {
		total++
	}
	if init {
		total++
	}
	if configs {
		total += 2
	}
	return func(label string) {
		if !colors() {
			fmt.Printf("  [%d/%d] %s\n", done, total, label)
		} else {
			w := min(26, max(8, width()-36))
			n := done * w / total
			fmt.Printf("  \x1b[38;5;81m%s\x1b[38;5;240m%s\x1b[0m \x1b[38;5;79m%3d%%\x1b[0m  %s\n", strings.Repeat("━", n), strings.Repeat("─", w-n), done*100/total, label)
		}
		done++
	}
}

func downloadStatus(msg string) {
	if colors() && strings.HasPrefix(msg, "下载中 ") {
		var pct int
		if _, err := fmt.Sscanf(msg, "下载中 %d%%", &pct); err == nil && pct >= 0 && pct <= 100 {
			n := pct / 5
			fmt.Printf("\r\x1b[2K  \x1b[38;5;141m%s\x1b[38;5;240m%s\x1b[0m %s", strings.Repeat("━", n), strings.Repeat("─", 20-n), msg)
			return
		}
	}
	if colors() {
		fmt.Print("\r\x1b[2K")
	}
	fmt.Println("  ·", msg)
}

package packages

import (
	"context"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
)

// Install batches adjacent native packages, but never moves an upstream
// download ahead of its dependencies. Only the package manager runs as root.
func Install(ctx context.Context, distro string, steps []Step, progress func(string)) error {
	if progress == nil {
		progress = func(s string) { fmt.Fprintln(os.Stderr, s) }
	}
	var pending []Item
	flush := func() error {
		if len(pending) == 0 {
			return nil
		}
		if err := installNative(ctx, distro, pending, progress); err != nil {
			return err
		}
		pending = pending[:0]
		return nil
	}
	checkedApt := false
	if distro == "arch" {
		if _, err := os.Stat("/var/lib/pacman/sync/core.db"); os.IsNotExist(err) {
			progress("Pacman · 初始化软件包索引")
			if err := privileged(ctx, "pacman", "-Sy", "--noconfirm"); err != nil {
				return err
			}
		}
	}
	for _, step := range steps {
		if err := ctx.Err(); err != nil {
			return err
		}
		item := step.Item
		if item.Installed() {
			progress("复用已安装的 " + item.Name)
			continue
		}
		manager, pkg := item.native(distro)
		if manager == "" {
			return fmt.Errorf("当前发行版 %q 不支持安装 %s", distro, item.ID)
		}
		if alias := item.aliasPath(); alias != "" {
			if err := exposeAlias(item, alias, progress); err != nil {
				return err
			}
			continue
		}
		upstream := item.preferRelease(manager)
		if manager == "apt" && !checkedApt && (!upstream || missingCA()) {
			checkedApt = true
			// Minimal Debian/Ubuntu images often ship without package lists.
			if lists, _ := filepath.Glob("/var/lib/apt/lists/*Packages*"); len(lists) == 0 {
				progress("初始化 APT 软件包索引")
				if err := privileged(ctx, "apt-get", "update"); err != nil {
					return err
				}
			}
		}
		if !upstream && item.hasRelease() && !available(ctx, manager, pkg) {
			if err := ctx.Err(); err != nil {
				return err
			}
			progress(manager + " 未找到可安装的 " + pkg + "，改用 GitHub 发行包")
			upstream = true
		}
		if upstream {
			if err := flush(); err != nil {
				return err
			}
			if manager == "apt" && missingCA() {
				progress("APT 安装 HTTPS 根证书 ca-certificates")
				if err := privileged(ctx, "apt-get", "install", "-y", "--no-install-recommends", "ca-certificates"); err != nil {
					return err
				}
			}
			if err := installRelease(ctx, item, progress); err != nil {
				return fmt.Errorf("安装 %s: %w", item.ID, err)
			}
		} else {
			pending = append(pending, item)
		}
	}
	return flush()
}

// Only probe packages that have a verified alternative. A failed install
// (e.g. sudo cancellation or a broken transaction) must not trigger a retry.
func available(ctx context.Context, manager, pkg string) bool {
	switch manager {
	case "apt":
		cmd := exec.CommandContext(ctx, "apt-cache", "policy", pkg)
		cmd.Env = append(os.Environ(), "LC_ALL=C")
		out, err := cmd.Output()
		if err != nil {
			return false
		}
		for line := range strings.SplitSeq(string(out), "\n") {
			if version, found := strings.CutPrefix(strings.TrimSpace(line), "Candidate: "); found {
				return version != "(none)"
			}
		}
		return false
	case "pacman":
		return exec.CommandContext(ctx, "pacman", "-Si", pkg).Run() == nil
	case "dnf":
		return exec.CommandContext(ctx, "dnf", "-q", "list", "--available", pkg).Run() == nil
	}
	return false
}

func privileged(ctx context.Context, program string, args ...string) error {
	if os.Geteuid() != 0 {
		args = append([]string{"--", program}, args...)
		program = "sudo"
	}
	cmd := exec.CommandContext(ctx, program, args...)
	cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
	if err := cmd.Run(); err != nil {
		if ctx.Err() != nil {
			return ctx.Err()
		}
		return fmt.Errorf("%s %s: %w", program, strings.Join(args, " "), err)
	}
	return nil
}

func installNative(ctx context.Context, distro string, items []Item, progress func(string)) error {
	manager, _ := items[0].native(distro)
	names := make([]string, len(items))
	for i, item := range items {
		_, names[i] = item.native(distro)
	}
	progress(manager + " 安装: " + strings.Join(names, " "))
	var err error
	switch manager {
	case "apt":
		err = privileged(ctx, "apt-get", append([]string{"install", "-y"}, names...)...)
	case "pacman":
		err = privileged(ctx, "pacman", append([]string{"-S", "--needed", "--noconfirm"}, names...)...)
	case "dnf":
		err = privileged(ctx, "dnf", append([]string{"install", "-y"}, names...)...)
	}
	if err != nil {
		return err
	}
	for _, item := range items {
		if item.Installed() {
			continue
		}
		if alias := item.aliasPath(); alias != "" {
			err = exposeAlias(item, alias, progress)
		} else if item.hasRelease() {
			progress(item.Name + " 的系统包未提供所需版本，改用 GitHub 发行包")
			err = installRelease(ctx, item, progress)
		} else {
			err = fmt.Errorf("安装后未找到可用的 %s，请检查版本与 PATH", item.Binary)
		}
		if err != nil {
			return fmt.Errorf("安装 %s: %w", item.ID, err)
		}
	}
	return nil
}

func missingCA() bool {
	if os.Getenv("SSL_CERT_FILE") != "" || os.Getenv("SSL_CERT_DIR") != "" {
		return false
	}
	_, err := os.Stat("/etc/ssl/certs/ca-certificates.crt")
	return os.IsNotExist(err)
}

func binDir() (string, error) {
	dir := os.Getenv("XDG_BIN_HOME")
	if !filepath.IsAbs(dir) {
		home, err := os.UserHomeDir()
		if err != nil {
			return "", err
		}
		dir = filepath.Join(home, ".local", "bin")
	}
	return dir, os.MkdirAll(dir, 0755)
}

func exposeAlias(item Item, target string, progress func(string)) error {
	dir, err := binDir()
	if err != nil {
		return err
	}
	link := filepath.Join(dir, item.Binary)
	progress("复用系统命令: " + link + " → " + target)
	if err := os.Symlink(target, link); err != nil {
		return err
	}
	if !item.Installed() {
		return fmt.Errorf("请将 %s 加入 PATH", dir)
	}
	return nil
}

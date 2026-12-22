package main

import (
	"bufio"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"

	"golang.org/x/term"
)

type system struct {
	distro, name, manager, session, arch string
	state, data, bin                     string
}

// Parse the two fields we need as data; never source shell code from os-release.
func osRelease(text string) (id, name string) {
	for line := range strings.Lines(text) {
		k, v, ok := strings.Cut(strings.TrimSpace(line), "=")
		if !ok {
			continue
		}
		if s, err := strconv.Unquote(v); err == nil {
			v = s
		} else {
			v = strings.Trim(v, "'")
		}
		switch k {
		case "ID":
			id = v
		case "PRETTY_NAME":
			name = v
		}
	}
	if id == "" {
		id = "unknown"
	}
	if name == "" {
		name = id
	}
	return
}

func detect() (system, error) {
	home, err := os.UserHomeDir()
	if err != nil {
		return system{}, err
	}
	if !filepath.IsAbs(home) {
		return system{}, fmt.Errorf("HOME 必须是绝对路径")
	}
	for _, key := range []string{"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME", "XDG_BIN_HOME"} {
		if v := os.Getenv(key); v != "" && !filepath.IsAbs(v) {
			return system{}, fmt.Errorf("%s 必须是绝对路径", key)
		}
	}
	xdg := func(k, def string) string {
		if v := os.Getenv(k); v != "" {
			return filepath.Clean(v)
		}
		return filepath.Join(home, def)
	}
	b, err := os.ReadFile("/etc/os-release")
	if os.IsNotExist(err) {
		b, err = os.ReadFile("/usr/lib/os-release")
	}
	if err != nil {
		return system{}, err
	}
	id, name := osRelease(string(b))
	mgr := map[string]string{"debian": "apt", "ubuntu": "apt", "arch": "pacman", "fedora": "dnf"}[id]
	if mgr == "" {
		mgr = "仅配置"
	}
	session := os.Getenv("XDG_CURRENT_DESKTOP")
	if v := os.Getenv("XDG_SESSION_TYPE"); v != "" {
		session = strings.TrimSpace(session + " " + v)
	}
	if session == "" {
		session = "TTY"
	}
	s := system{distro: id, name: name, manager: mgr, arch: runtime.GOARCH, session: session,
		state: filepath.Join(xdg("XDG_STATE_HOME", ".local/state"), "starlight"),
		data:  filepath.Join(xdg("XDG_DATA_HOME", ".local/share"), "starlight"),
		bin:   xdg("XDG_BIN_HOME", ".local/bin")}
	return s, nil
}

func (s system) String() string {
	return fmt.Sprintf("%s  ·  %s  ·  %s  ·  %s", s.name, s.arch, s.manager, s.session)
}

func width() int {
	w, _, err := term.GetSize(int(os.Stdout.Fd()))
	if err != nil || w < 1 {
		return 80
	}
	return w
}
func interactive() bool {
	return term.IsTerminal(int(os.Stdin.Fd())) && term.IsTerminal(int(os.Stdout.Fd()))
}
func colors() bool {
	_, off := os.LookupEnv("NO_COLOR")
	return !off && os.Getenv("TERM") != "dumb" && term.IsTerminal(int(os.Stdout.Fd()))
}
func confirm(yes bool) (bool, error) {
	if yes {
		return true, nil
	}
	if !interactive() {
		return false, fmt.Errorf("非交互运行：请先用 --dry-run 预览，确认后加 --yes")
	}
	fmt.Print("\n  执行上述操作？ [y/N] ")
	line, err := bufio.NewReader(os.Stdin).ReadString('\n')
	if err != nil {
		return false, err
	}
	switch strings.ToLower(strings.TrimSpace(line)) {
	case "y", "yes", "是":
		return true, nil
	}
	fmt.Println("  已取消。")
	return false, nil
}

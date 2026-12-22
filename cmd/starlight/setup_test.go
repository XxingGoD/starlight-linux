package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/XxingGoD/starlight-linux/internal/deploy"
	"github.com/XxingGoD/starlight-linux/internal/presets"
	"github.com/pelletier/go-toml/v2"
)

func isolated(t *testing.T) system {
	t.Helper()
	dir := t.TempDir()
	t.Setenv("HOME", dir)
	t.Setenv("PATH", "/nonexistent")
	for _, key := range []string{"XDG_BIN_HOME", "XDG_CONFIG_HOME", "XDG_STATE_HOME", "XDG_DATA_HOME"} {
		t.Setenv(key, filepath.Join(dir, key))
	}
	s, err := detect()
	if err != nil {
		t.Fatal(err)
	}
	return s
}
func TestLegacyTmux(t *testing.T) {
	s := isolated(t)
	home := os.Getenv("HOME")
	t.Setenv("XDG_CONFIG_HOME", "")
	if err := os.Mkdir(filepath.Join(home, ".config"), 0700); err != nil {
		t.Fatal(err)
	}
	checkout := t.TempDir()
	if err := os.Symlink(checkout, filepath.Join(home, ".config/tmux")); err != nil {
		t.Fatal(err)
	}
	if err := setup(t.Context(), s, "config", options{yes: true}, []string{"tmux"}); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(home, ".tmux.conf")); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(checkout, "tmux.conf")); !os.IsNotExist(err) {
		t.Fatal("wrote through linked tmux directory")
	}
}

func TestOfflineDeployment(t *testing.T) {
	for _, mode := range []string{"link", "copy"} {
		t.Run(mode, func(t *testing.T) {
			s := isolated(t)
			ns := presets.Names()
			targets, err := presets.Targets(ns)
			if err != nil {
				t.Fatal(err)
			}
			cfg := os.Getenv("XDG_CONFIG_HOME")
			if err = os.MkdirAll(cfg, 0700); err != nil {
				t.Fatal(err)
			}
			dest := filepath.Join(cfg, "starship.toml")
			if err = os.Symlink("missing", dest); err != nil {
				t.Fatal(err)
			}
			for range 2 {
				if err := setup(t.Context(), s, "config", options{yes: true, mode: mode}, ns); err != nil {
					t.Fatal(err)
				}
			}
			ids, err := deploy.List(s.state)
			if err != nil || len(ids) != 1 {
				t.Fatalf("re-apply created extra backups: %v %v", ids, err)
			}
			for _, name := range []string{"starship.toml", "yazi/yazi.toml", "yazi/keymap.toml", "yazi/theme.toml", "yazi/package.toml"} {
				data, err := os.ReadFile(filepath.Join(cfg, name))
				if err != nil {
					t.Fatal(err)
				}
				var conf map[string]any
				if err := toml.Unmarshal(data, &conf); err != nil {
					t.Fatal(name, err)
				}
			}
			for _, p := range targets {
				info, err := os.Lstat(p)
				if err != nil || (info.Mode()&os.ModeSymlink != 0) != (mode == "link") {
					t.Fatal(p, err)
				}
			}
			if err := deploy.Restore(s.state, "latest"); err != nil {
				t.Fatal(err)
			}
			if before, err := os.Readlink(dest); err != nil || before != "missing" {
				t.Fatal("dangling symlink lost")
			}
			for _, p := range targets {
				if p != dest {
					if _, err := os.Lstat(p); !os.IsNotExist(err) {
						t.Fatal("new file not rolled back:", p)
					}
				}
			}
		})
	}
}
func TestManifest(t *testing.T) {
	s := isolated(t)
	root := t.TempDir()
	if err := os.WriteFile(filepath.Join(root, "prefs"), []byte(`system={{.Distro}}`), 0600); err != nil {
		t.Fatal(err)
	}
	path := filepath.Join(root, "selection.toml")
	run := func(target string, dry bool) error {
		data := `[[dotfiles]]
source = "prefs"
template = true
target = "` + target + `"`
		if err := os.WriteFile(path, []byte(data), 0600); err != nil {
			t.Fatal(err)
		}
		return setup(t.Context(), s, "apply", options{yes: true, dry: dry}, []string{path})
	}
	if run("../escaped", false) == nil {
		t.Fatal("parent traversal")
	}
	if err := run("example/prefs", true); err != nil {
		t.Fatal(err)
	}
	for _, dir := range []string{s.state, s.data, os.Getenv("XDG_CONFIG_HOME")} {
		if _, err := os.Stat(dir); !os.IsNotExist(err) {
			t.Fatal("dry run touched", dir)
		}
	}
	if err := run("example/prefs", false); err != nil {
		t.Fatal(err)
	}
	got, err := os.ReadFile(filepath.Join(os.Getenv("XDG_CONFIG_HOME"), "example/prefs"))
	if err != nil || string(got) != "system="+s.distro {
		t.Fatal(string(got), err)
	}
}
func TestDistribution(t *testing.T) {
	id, name := osRelease("ID=ubuntu\nPRETTY_NAME=\"Ubuntu 26.04 LTS\"\nID_LIKE=debian\n")
	if id != "ubuntu" || !strings.Contains(name, "26.04") {
		t.Fatal(id, name)
	}
}

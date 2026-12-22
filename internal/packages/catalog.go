package packages

import (
	"context"
	_ "embed"
	"fmt"
	"os/exec"
	"runtime"
	"time"

	"github.com/pelletier/go-toml/v2"
)

//go:embed catalog.toml
var catalog []byte

//go:embed releases.toml
var releases []byte

type Item struct {
	ID, Name, Category, Description string
	Deps                            []string
	Binary, Alias                   string
	Apt, Arch, Fedora               string
	release                         *release
}

type Step struct {
	Item      Item
	Installed bool
	Source    string
}

func Catalog() ([]Item, error) {
	var data struct{ Item []Item }
	if err := toml.Unmarshal(catalog, &data); err != nil {
		return nil, fmt.Errorf("读取软件目录: %w", err)
	}
	var pins map[string]*release
	if err := toml.Unmarshal(releases, &pins); err != nil {
		return nil, fmt.Errorf("读取发行包信息: %w", err)
	}
	for i := range data.Item {
		item := &data.Item[i]
		if item.Binary == "" {
			item.Binary = item.ID
		}
		item.release = pins[item.ID]
	}
	return data.Item, nil
}

// Plan orders each dependency before its consumers, preserving selection order
// for unrelated items. Repository availability is only checked during Install.
func Plan(items []Item, distro string, ids []string) ([]Step, error) {
	byID := make(map[string]*Item, len(items))
	for i := range items {
		if id := items[i].ID; byID[id] != nil || id == "" {
			return nil, fmt.Errorf("软件 ID 重复或为空: %q", id)
		}
		byID[items[i].ID] = &items[i]
	}
	const (
		visiting = 1
		done     = 2
	)
	state := make(map[string]int, len(ids))
	steps := make([]Step, 0, len(ids))
	var visit func(string) error
	visit = func(id string) error {
		switch state[id] {
		case visiting:
			return fmt.Errorf("软件依赖成环: %s", id)
		case done:
			return nil
		}
		item := byID[id]
		if item == nil {
			return fmt.Errorf("未知软件: %s", id)
		}
		state[id] = visiting
		for _, dep := range item.Deps {
			if err := visit(dep); err != nil {
				return fmt.Errorf("%s 依赖 %w", id, err)
			}
		}
		step, err := item.plan(distro)
		if err != nil {
			return err
		}
		steps = append(steps, step)
		state[id] = done
		return nil
	}
	for _, id := range ids {
		if err := visit(id); err != nil {
			return nil, err
		}
	}
	return steps, nil
}

func (item Item) native(distro string) (string, string) {
	var manager, pkg string
	switch distro {
	case "debian", "ubuntu":
		manager, pkg = "apt", item.Apt
	case "arch":
		manager, pkg = "pacman", item.Arch
	case "fedora":
		manager, pkg = "dnf", item.Fedora
	}
	if pkg == "" {
		pkg = item.ID
	}
	return manager, pkg
}

func (item Item) plan(distro string) (Step, error) {
	if item.Binary == "" {
		item.Binary = item.ID
	}
	step := Step{Item: item}
	if item.Installed() {
		step.Installed, step.Source = true, "已安装"
		return step, nil
	}
	manager, pkg := item.native(distro)
	if manager == "" {
		return Step{}, fmt.Errorf("当前发行版 %q 不支持安装 %s", distro, item.ID)
	}
	switch {
	case item.aliasPath() != "":
		step.Source = "链接 " + item.Alias + " → " + item.Binary
	case item.preferRelease(manager):
		step.Source = "GitHub (SHA256)"
	default:
		step.Source = manager + " " + pkg
		if item.hasRelease() {
			step.Source += " / GitHub (SHA256)"
		}
	}
	if manager == "apt" && item.hasRelease() && missingCA() {
		step.Source += "（下载时需 ca-certificates）"
	}
	return step, nil
}

func (item Item) hasRelease() bool {
	return item.release != nil && (runtime.GOARCH == "amd64" || runtime.GOARCH == "arm64")
}

func (item Item) preferRelease(manager string) bool {
	if item.ID != "neovim" || !item.hasRelease() {
		return false
	}
	// Don't install a second, obsolete system copy over an existing Neovim.
	_, err := exec.LookPath(item.Binary)
	return manager == "apt" || err == nil
}

func (item Item) aliasPath() string {
	if item.Alias == "" {
		return ""
	}
	path, err := exec.LookPath(item.Alias)
	if err != nil {
		return ""
	}
	return path
}

// Installed reports whether the canonical command is usable on PATH.
func (item Item) Installed() bool {
	if item.Binary == "" {
		item.Binary = item.ID
	}
	path, err := exec.LookPath(item.Binary)
	if err != nil {
		return false
	}
	if item.ID != "neovim" {
		return true
	}
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	out, err := exec.CommandContext(ctx, path, "--version").Output()
	return err == nil && compatibleNvim(string(out))
}

func compatibleNvim(version string) bool {
	var major, minor int
	_, err := fmt.Sscanf(version, "NVIM v%d.%d", &major, &minor)
	return err == nil && (major > 0 || major == 0 && minor >= 12)
}

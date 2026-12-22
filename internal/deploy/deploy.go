// Package deploy installs dotfiles without traversing links at their destinations.
package deploy

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"syscall"
	"time"
	"unicode/utf8"
)

type Entry struct {
	Source, Target string
}

const (
	idLayout = "20060102T150405.000000000Z"
	active   = "manifest.json"
)

type record struct {
	Target   string `json:"target"`
	Original string `json:"original,omitempty"`
}

func validPath(path string) bool {
	return filepath.IsAbs(path) && path != "/" && path == filepath.Clean(path) && utf8.ValidString(path)
}

func overlap(a, b string) bool {
	return a == b || strings.HasPrefix(a, b+"/") || strings.HasPrefix(b, a+"/")
}

func checkTargets(state string, records []record) error {
	for i, r := range records {
		if !validPath(r.Target) || overlap(state, r.Target) {
			return fmt.Errorf("目标路径无效或与状态目录重叠：%q", r.Target)
		}
		for _, prev := range records[:i] {
			if overlap(prev.Target, r.Target) {
				return fmt.Errorf("部署目标重叠：%s 和 %s", prev.Target, r.Target)
			}
		}
		if err := checkDir(filepath.Dir(r.Target)); err != nil && !errors.Is(err, os.ErrNotExist) {
			return err
		}
	}
	return nil
}

// Resolve source links before touching state. Never resolve the target leaf:
// even a dangling link there is an existing object to back up.
func prepare(state string, entries []Entry, mode string) ([]Entry, error) {
	if mode != "link" && mode != "copy" {
		return nil, fmt.Errorf("部署模式必须是 link 或 copy：%q", mode)
	}
	targets := make([]record, len(entries))
	for i, e := range entries {
		targets[i].Target = e.Target
	}
	if err := checkTargets(state, targets); err != nil {
		return nil, err
	}
	resolved := make([]Entry, len(entries))
	for i, e := range entries {
		if !validPath(e.Source) {
			return nil, fmt.Errorf("源路径无效：%q", e.Source)
		}
		source, err := filepath.EvalSymlinks(e.Source)
		if err != nil {
			return nil, err
		}
		if source == "/" || overlap(source, filepath.Join(state, "backups")) {
			return nil, fmt.Errorf("源路径与备份目录重叠：%s", source)
		}
		for _, t := range targets {
			if overlap(t.Target, e.Source) || overlap(t.Target, source) {
				return nil, fmt.Errorf("源与目标重叠：%s 和 %s", e.Source, t.Target)
			}
		}
		resolved[i] = Entry{Source: source, Target: e.Target}
	}
	return resolved, nil
}

// Apply returns an empty ID if all targets already match.
func Apply(stateDir string, entries []Entry, mode string) (string, error) {
	resolved, err := prepare(stateDir, entries, mode)
	if err != nil {
		return "", err
	}
	root, err := openBackups(stateDir, true)
	if err != nil {
		return "", err
	}
	defer root.Close()
	changes := resolved[:0]
	for _, e := range resolved {
		same, err := matches(e, mode)
		if err != nil {
			return "", err
		}
		if !same {
			changes = append(changes, e)
		}
	}
	if len(changes) == 0 {
		return "", nil
	}
	id := time.Now().UTC().Format(idLayout)
	dir := filepath.Join(root.Name(), id)
	if err := os.Mkdir(dir, 0700); err != nil {
		return "", err
	}
	tx := transaction{dir: dir}
	if err := tx.install(changes, mode); err != nil {
		err = tx.rollback(err)
		syscall.Rmdir(dir) // Leave non-empty backups intact on a rollback failure.
		return "", err
	}
	return id, nil
}

func validID(id string) bool {
	t, err := time.Parse(idLayout, id)
	return err == nil && t.Format(idLayout) == id
}

// List returns unrestored deployments, newest first.
func List(stateDir string) ([]string, error) {
	root, err := openBackups(stateDir, false)
	if errors.Is(err, os.ErrNotExist) {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	defer root.Close()
	return list(root.Name())
}

func list(root string) ([]string, error) {
	dirs, err := os.ReadDir(root)
	if err != nil {
		return nil, err
	}
	var ids []string
	for _, d := range dirs {
		if !d.IsDir() || !validID(d.Name()) {
			continue
		}
		info, err := os.Lstat(filepath.Join(root, d.Name(), active))
		if errors.Is(err, os.ErrNotExist) {
			continue
		}
		if err != nil {
			return nil, err
		}
		if info.Mode().IsRegular() {
			ids = append(ids, d.Name())
		}
	}
	slices.Reverse(ids)
	return ids, nil
}

// Restore consumes one deployment. Displaced targets, including user edits,
// remain in the backup instead of being deleted, even for new installations.
func Restore(stateDir, id string) error {
	root, err := openBackups(stateDir, false)
	if err != nil {
		return err
	}
	defer root.Close()
	if id == "latest" {
		ids, err := list(root.Name())
		if err != nil {
			return err
		}
		if len(ids) == 0 {
			return errors.New("没有可恢复的备份")
		}
		id = ids[0]
	}
	if !validID(id) {
		return fmt.Errorf("备份 ID 无效：%q", id)
	}
	dir := filepath.Join(root.Name(), id)
	if err := checkDir(dir); err != nil {
		return err
	}
	path := filepath.Join(dir, active)
	info, err := os.Lstat(path)
	if err != nil {
		return err
	}
	if !info.Mode().IsRegular() {
		return fmt.Errorf("备份清单不是普通文件：%s", path)
	}
	data, err := os.ReadFile(path)
	if err != nil {
		return err
	}
	var records []record
	if err := json.Unmarshal(data, &records); err != nil {
		return err
	}
	if len(records) == 0 {
		return errors.New("备份清单为空")
	}
	if err := checkTargets(stateDir, records); err != nil {
		return err
	}
	tx := transaction{dir: dir}
	if err := tx.restore(records); err != nil {
		return tx.rollback(err)
	}
	return nil
}

// Serialize readers and writers on the backup directory, not a replaceable
// lock file. A read of a fresh state directory should not create anything.
func openBackups(state string, create bool) (*os.File, error) {
	if !validPath(state) {
		return nil, fmt.Errorf("状态目录无效：%q", state)
	}
	path := filepath.Join(state, "backups")
	if err := checkDir(path); err != nil {
		if !create || !errors.Is(err, os.ErrNotExist) {
			return nil, err
		}
		if err := os.MkdirAll(path, 0700); err != nil {
			return nil, err
		}
	}
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	if err := syscall.Flock(int(f.Fd()), syscall.LOCK_EX); err != nil {
		f.Close()
		return nil, err
	}
	return f, nil
}

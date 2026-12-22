package deploy

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"syscall"
)

// Journal every successful rename, including half-finished exchanges. Undo in
// reverse order without overwriting an object newly placed at the old path.
type move struct{ from, to string }

type transaction struct {
	dir     string
	moves   []move
	parents []string
	stages  []string
}

func rename(from, to string) error {
	if err := checkDir(filepath.Dir(from)); err != nil {
		return err
	}
	if err := checkDir(filepath.Dir(to)); err != nil {
		return err
	}
	if _, err := os.Lstat(to); err == nil {
		return fmt.Errorf("拒绝覆盖已存在的路径：%s", to)
	} else if !errors.Is(err, os.ErrNotExist) {
		return err
	}
	return os.Rename(from, to)
}

func (tx *transaction) move(from, to string) error {
	if err := rename(from, to); err != nil {
		return err
	}
	tx.moves = append(tx.moves, move{from, to})
	return nil
}

func (tx *transaction) rollback(cause error) error {
	for i := len(tx.moves) - 1; i >= 0; i-- {
		m := tx.moves[i]
		if err := rename(m.to, m.from); err != nil {
			cause = errors.Join(cause, fmt.Errorf("回滚失败，备份目录 %s：%w", tx.dir, err))
		}
	}
	tx.cleanStages()
	for i := len(tx.parents) - 1; i >= 0; i-- {
		// Only remove directories we created, and only if still empty.
		if err := syscall.Rmdir(tx.parents[i]); err != nil {
			cause = errors.Join(cause, err)
		}
	}
	return cause
}

func (tx *transaction) cleanStages() {
	for _, stage := range tx.stages {
		// Only private staging directories, never the target or a backup.
		os.RemoveAll(stage)
	}
}

// Walk from the root using Lstat. Without a journal, only validate.
func ensureDir(path string, created *[]string) error {
	if path == "/" {
		return nil
	}
	if err := ensureDir(filepath.Dir(path), created); err != nil {
		return err
	}
	info, err := os.Lstat(path)
	if created != nil && errors.Is(err, os.ErrNotExist) {
		if err := os.Mkdir(path, 0700); err != nil {
			return err
		}
		*created = append(*created, path)
		return nil
	}
	if err != nil {
		return err
	}
	if !info.IsDir() {
		return fmt.Errorf("路径不是目录或含有符号链接：%s", path)
	}
	return nil
}

func (tx *transaction) locations(target, kind string, i int) (string, string) {
	name := fmt.Sprintf("%s-%d", kind, i)
	local := ".starlight-linux-" + filepath.Base(tx.dir) + "-" + name
	return filepath.Join(tx.dir, name), filepath.Join(filepath.Dir(target), local)
}

// Rename the actual object, preserving links (even dangling ones), permissions
// and metadata. On another filesystem, keep it alongside the destination.
func (tx *transaction) stash(target, kind string, i int) (string, error) {
	info, err := os.Lstat(target)
	if errors.Is(err, os.ErrNotExist) {
		return "", nil
	}
	if err != nil {
		return "", err
	}
	if !info.IsDir() && !info.Mode().IsRegular() && info.Mode()&os.ModeSymlink == 0 {
		return "", fmt.Errorf("拒绝替换特殊文件：%s", target)
	}
	path, local := tx.locations(target, kind, i)
	if err := tx.move(target, path); errors.Is(err, syscall.EXDEV) {
		return local, tx.move(target, local)
	} else if err != nil {
		return "", err
	}
	return path, nil
}

func (tx *transaction) install(entries []Entry, mode string) error {
	// Stage every replacement on its destination filesystem before moving
	// the first original. A bad source cannot leave a half-copied target.
	for _, e := range entries {
		parent := filepath.Dir(e.Target)
		if err := ensureDir(parent, &tx.parents); err != nil {
			return err
		}
		stage, err := os.MkdirTemp(parent, ".starlight-linux-*")
		if err != nil {
			return err
		}
		tx.stages = append(tx.stages, stage)
		next := filepath.Join(stage, "next")
		if mode == "link" {
			err = os.Symlink(e.Source, next)
		} else {
			err = copyTree(e.Source, next)
		}
		if err != nil {
			return err
		}
	}
	records := make([]record, len(entries))
	for i, e := range entries {
		original, err := tx.stash(e.Target, "original", i)
		if err != nil {
			return err
		}
		records[i] = record{Target: e.Target, Original: original}
		if err := tx.move(filepath.Join(tx.stages[i], "next"), e.Target); err != nil {
			return err
		}
	}
	data, err := json.MarshalIndent(records, "", "  ")
	if err != nil {
		return err
	}
	pending := filepath.Join(tx.dir, "pending.json")
	if err := os.WriteFile(pending, data, 0600); err != nil {
		return err
	}
	if err := rename(pending, filepath.Join(tx.dir, active)); err != nil {
		return err
	}
	tx.cleanStages()
	return nil
}

func (tx *transaction) restore(records []record) error {
	for i, r := range records {
		if r.Original != "" {
			path, local := tx.locations(r.Target, "original", i)
			if r.Original != path && r.Original != local {
				return fmt.Errorf("备份清单中的原件路径无效：%s", r.Original)
			}
			if _, err := os.Lstat(r.Original); err != nil {
				return err
			}
		}
	}
	for i, r := range records {
		if _, err := tx.stash(r.Target, "displaced", i); err != nil {
			return err
		}
		if r.Original != "" {
			if err := ensureDir(filepath.Dir(r.Target), &tx.parents); err != nil {
				return err
			}
			if err := tx.move(r.Original, r.Target); err != nil {
				return err
			}
		}
	}
	return rename(filepath.Join(tx.dir, active), filepath.Join(tx.dir, "restored.json"))
}

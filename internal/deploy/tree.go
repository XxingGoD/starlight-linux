package deploy

import (
	"bytes"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
)

// MatchingLink keeps an identical prior rendering without reusing a user-edited
// source for a different deployment. Never follow an unmanaged destination.
func (e Entry) MatchingLink(root string) string {
	old, err := os.Readlink(e.Target)
	if err != nil || !filepath.IsAbs(old) {
		return ""
	}
	rel, err := filepath.Rel(root, old)
	if err != nil || !filepath.IsLocal(rel) || rel == "." {
		return ""
	}
	resolved, err := filepath.EvalSymlinks(old)
	if err != nil || resolved != old {
		return ""
	}
	a, err := os.Lstat(e.Source)
	if err != nil {
		return ""
	}
	b, err := os.Lstat(old)
	if err != nil {
		return ""
	}
	if same, err := sameTree(e.Source, old, a, b); err == nil && same {
		return old
	}
	return ""
}

func checkDir(path string) error {
	return ensureDir(path, nil)
}

func matches(e Entry, mode string) (bool, error) {
	src, err := os.Lstat(e.Source)
	if err != nil {
		return false, err
	}
	if !src.Mode().IsRegular() && !src.IsDir() {
		return false, fmt.Errorf("源必须是普通文件或目录：%s", e.Source)
	}
	dst, err := os.Lstat(e.Target)
	if errors.Is(err, os.ErrNotExist) {
		return false, nil
	}
	if err != nil {
		return false, err
	}
	if mode == "link" {
		if dst.Mode()&os.ModeSymlink == 0 {
			return false, nil
		}
		link, err := os.Readlink(e.Target)
		if err != nil {
			return false, err
		}
		if filepath.IsAbs(link) {
			return link == e.Source, nil
		}
		rel, err := filepath.Rel(filepath.Dir(e.Target), e.Source)
		return link == rel, err
	}
	return sameTree(e.Source, e.Target, src, dst)
}

func sameTree(from, to string, a, b os.FileInfo) (bool, error) {
	if a.Mode().Type() != b.Mode().Type() || a.Mode().Perm() != b.Mode().Perm() {
		return false, nil
	}
	switch {
	case a.IsDir():
		x, err := os.ReadDir(from)
		if err != nil {
			return false, err
		}
		y, err := os.ReadDir(to)
		if err != nil || len(x) != len(y) {
			return false, err
		}
		for i, child := range x {
			name := child.Name()
			if name != y[i].Name() {
				return false, nil
			}
			xi, err := child.Info()
			if err != nil {
				return false, err
			}
			yi, err := y[i].Info()
			if err != nil {
				return false, err
			}
			if same, err := sameTree(filepath.Join(from, name), filepath.Join(to, name), xi, yi); err != nil || !same {
				return false, err
			}
		}
		return true, nil
	case a.Mode()&os.ModeSymlink != 0:
		x, err := os.Readlink(from)
		if err != nil {
			return false, err
		}
		y, err := os.Readlink(to)
		return x == y, err
	case a.Mode().IsRegular() && a.Size() == b.Size():
		return sameFile(from, to)
	}
	return false, nil
}

func sameFile(from, to string) (bool, error) {
	a, err := os.Open(from)
	if err != nil {
		return false, err
	}
	defer a.Close()
	b, err := os.Open(to)
	if err != nil {
		return false, err
	}
	defer b.Close()
	var x, y [32768]byte
	for {
		n, err := a.Read(x[:])
		if err == io.EOF {
			return true, nil
		}
		if err != nil {
			return false, err
		}
		if _, err := io.ReadFull(b, y[:n]); err != nil {
			return false, err
		}
		if !bytes.Equal(x[:n], y[:n]) {
			return false, nil
		}
	}
}

// Build a new tree exclusively. Nested symlinks retain their exact link text;
// no copy or comparison ever descends into them.
func copyTree(from, to string) error {
	info, err := os.Lstat(from)
	if err != nil {
		return err
	}
	switch {
	case info.IsDir():
		if err := os.Mkdir(to, 0700); err != nil {
			return err
		}
		children, err := os.ReadDir(from)
		if err != nil {
			return err
		}
		for _, c := range children {
			if err := copyTree(filepath.Join(from, c.Name()), filepath.Join(to, c.Name())); err != nil {
				return err
			}
		}
	case info.Mode()&os.ModeSymlink != 0:
		link, err := os.Readlink(from)
		if err != nil {
			return err
		}
		return os.Symlink(link, to)
	case info.Mode().IsRegular():
		src, err := os.Open(from)
		if err != nil {
			return err
		}
		defer src.Close()
		dst, err := os.OpenFile(to, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0600)
		if err != nil {
			return err
		}
		_, err = io.Copy(dst, src)
		if err := errors.Join(err, dst.Close()); err != nil {
			return err
		}
	default:
		return fmt.Errorf("无法复制特殊文件：%s", from)
	}
	return os.Chmod(to, info.Mode().Perm())
}

package packages

import (
	"archive/tar"
	"archive/zip"
	"compress/gzip"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"time"
)

type release struct{ Path, AMD64, ARM64 string }

func (r release) asset(arch string) (string, string) {
	machine, cpu, digest := "x86_64", "x86_64", r.AMD64
	if arch == "arm64" {
		machine, cpu, digest = "arm64", "aarch64", r.ARM64
	}
	replace := strings.NewReplacer("{machine}", machine, "{arch}", cpu, "{goarch}", arch)
	return "https://github.com/" + replace.Replace(r.Path), digest
}

func installRelease(ctx context.Context, item Item, progress func(string)) error {
	bin, err := binDir()
	if err != nil {
		return err
	}
	data := os.Getenv("XDG_DATA_HOME")
	if !filepath.IsAbs(data) {
		home, err := os.UserHomeDir()
		if err != nil {
			return err
		}
		data = filepath.Join(home, ".local", "share")
	}
	base := filepath.Join(data, "starlight", "packages")
	if err := os.MkdirAll(base, 0755); err != nil {
		return err
	}
	root, err := os.MkdirTemp(base, item.ID+"-")
	if err != nil {
		return err
	}
	published := false
	defer func() {
		if !published {
			os.RemoveAll(root)
		}
	}()

	url, digest := item.release.asset(runtime.GOARCH)
	if err := fetch(ctx, url, digest, root, item, progress); err != nil {
		return err
	}
	commands := []string{item.Binary}
	if item.ID == "yazi" {
		commands = append(commands, "ya")
	}
	for _, name := range commands {
		path := filepath.Join(root, "bin", name)
		out, err := exec.CommandContext(ctx, path, "--version").CombinedOutput()
		if err != nil {
			return fmt.Errorf("验证 %s: %w (%s)", name, err, strings.TrimSpace(string(out)))
		}
		if item.ID == "neovim" && !compatibleNvim(string(out)) {
			return fmt.Errorf("需要 Neovim ≥ 0.12")
		}
	}
	for _, name := range commands {
		if name == "ya" {
			if _, err := exec.LookPath(name); err == nil {
				continue
			}
		}
		link := filepath.Join(bin, name)
		if err := os.Symlink(filepath.Join(root, "bin", name), link); err != nil {
			return fmt.Errorf("创建命令链接（不会覆盖现有文件）: %w", err)
		}
		published = true
		progress("已安装 " + link)
	}
	if !item.Installed() {
		return fmt.Errorf("请将 %s 放在 PATH 首位", bin)
	}
	return nil
}

type downloadProgress struct {
	progress             func(string)
	total, written, next int64
}

func (p *downloadProgress) Write(data []byte) (int, error) {
	p.written += int64(len(data))
	if p.written >= p.next {
		if p.total > 0 {
			p.progress(fmt.Sprintf("下载中 %d%%", p.written*100/p.total))
			p.next = p.written + p.total/10
		} else {
			p.progress(fmt.Sprintf("已下载 %.1f MiB", float64(p.written)/(1<<20)))
			p.next = p.written + 4<<20
		}
	}
	return len(data), nil
}

// GitHub redirects to time-limited signed URLs. Report transport errors without
// printing the signed request, and retry only transient transfer failures.
func fetch(ctx context.Context, asset, digest, root string, item Item, progress func(string)) error {
	for attempt := 1; ; attempt++ {
		err := download(ctx, asset, digest, root, item, progress)
		if err == nil {
			return nil
		}
		var reqErr *url.Error
		if errors.As(err, &reqErr) {
			err = reqErr.Err
		}
		var network net.Error
		transient := errors.Is(err, io.EOF) || errors.Is(err, io.ErrUnexpectedEOF) || (errors.As(err, &network) && network.Timeout())
		if !transient || attempt >= 3 {
			return err
		}
		progress(fmt.Sprintf("传输中断，重新下载 %s（%d/3）", item.Name, attempt+1))
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-time.After(time.Duration(attempt) * time.Second):
		}
	}
}

func download(ctx context.Context, url, digest, root string, item Item, progress func(string)) error {
	ctx, cancel := context.WithTimeout(ctx, 10*time.Minute)
	defer cancel()
	progress("下载 " + url)
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, url, nil)
	if err != nil {
		return err
	}
	client := http.Client{CheckRedirect: func(next *http.Request, via []*http.Request) error {
		if next.URL.Scheme != "https" || len(via) > 8 {
			return fmt.Errorf("拒绝不安全或过多的重定向")
		}
		return nil
	}}
	resp, err := client.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return fmt.Errorf("下载失败: %s", resp.Status)
	}
	f, err := os.CreateTemp(root, "archive-")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	defer f.Close()
	h := sha256.New()
	meter := &downloadProgress{progress: progress, total: resp.ContentLength}
	_, err = io.Copy(io.MultiWriter(f, h, meter), io.LimitReader(resp.Body, 128<<20))
	if err != nil {
		return err
	}
	if meter.written > 0 && meter.total == meter.written {
		progress("下载中 100%")
	}
	if hex.EncodeToString(h.Sum(nil)) != digest {
		return fmt.Errorf("%s 下载内容的 SHA256 与发布记录不符", item.ID)
	}
	progress("SHA256 校验通过，解压 " + item.Name)
	if strings.HasSuffix(url, ".zip") {
		return extractYazi(f, root)
	}
	if _, err := f.Seek(0, io.SeekStart); err != nil {
		return err
	}
	return extractTar(f, root, item)
}

// Only materialize regular files in a fresh private directory. Neovim needs
// its complete runtime tree, while the other releases are single binaries.
func extractTar(src io.Reader, root string, item Item) error {
	gz, err := gzip.NewReader(src)
	if err != nil {
		return err
	}
	defer gz.Close()
	r := tar.NewReader(gz)
	for {
		h, err := r.Next()
		if err == io.EOF {
			return nil
		}
		if err != nil {
			return err
		}
		if h.Typeflag != tar.TypeReg {
			continue
		}
		name := filepath.Clean(h.Name)
		if !filepath.IsLocal(name) {
			return fmt.Errorf("归档路径无效: %s", h.Name)
		}
		path, mode := filepath.Join("bin", item.Binary), os.FileMode(0755)
		if item.ID == "neovim" {
			_, path, _ = strings.Cut(name, "/")
			if path == "" {
				continue
			}
			if h.Mode&0111 == 0 {
				mode = 0644
			}
		} else if filepath.Base(name) != item.Binary {
			continue
		}
		if err := writeFile(root, path, mode, r); err != nil {
			return err
		}
	}
}

func extractYazi(f *os.File, root string) error {
	stat, err := f.Stat()
	if err != nil {
		return err
	}
	r, err := zip.NewReader(f, stat.Size())
	if err != nil {
		return err
	}
	for _, entry := range r.File {
		name := filepath.Base(entry.Name)
		if !entry.Mode().IsRegular() || (name != "yazi" && name != "ya") {
			continue
		}
		src, err := entry.Open()
		if err != nil {
			return err
		}
		err = writeFile(root, filepath.Join("bin", name), 0755, src)
		src.Close()
		if err != nil {
			return err
		}
	}
	return nil
}

func writeFile(root, name string, mode os.FileMode, src io.Reader) error {
	dst := filepath.Join(root, name)
	if err := os.MkdirAll(filepath.Dir(dst), 0755); err != nil {
		return err
	}
	f, err := os.OpenFile(dst, os.O_WRONLY|os.O_CREATE|os.O_EXCL, mode)
	if err != nil {
		return err
	}
	_, err = io.Copy(f, src)
	closeErr := f.Close()
	if err != nil {
		return err
	}
	return closeErr
}

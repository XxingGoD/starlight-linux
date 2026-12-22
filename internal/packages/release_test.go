package packages

import (
	"archive/tar"
	"bytes"
	"compress/gzip"
	"crypto/sha256"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestDownloadRequiresMatchingDigest(t *testing.T) {
	var data bytes.Buffer
	gz := gzip.NewWriter(&data)
	w := tar.NewWriter(gz)
	const text = "example data"
	if err := w.WriteHeader(&tar.Header{Name: "example/bin/tool", Mode: 0755, Size: int64(len(text))}); err != nil {
		t.Fatal(err)
	}
	if _, err := w.Write([]byte(text)); err != nil {
		t.Fatal(err)
	}
	if err := w.Close(); err != nil {
		t.Fatal(err)
	}
	if err := gz.Close(); err != nil {
		t.Fatal(err)
	}
	server := httptest.NewServer(http.HandlerFunc(func(resp http.ResponseWriter, r *http.Request) { resp.Write(data.Bytes()) }))
	defer server.Close()
	root := t.TempDir()
	artifact := filepath.Join(root, "bin/tool")
	get := func(sha string) error {
		return fetch(t.Context(), server.URL, sha, root, Item{ID: "tool", Binary: "tool"}, func(s string) { t.Log(s) })
	}
	if err := get(strings.Repeat("0", 64)); err == nil || !strings.Contains(err.Error(), "SHA256") {
		t.Fatalf("unexpected checksum result %v", err)
	}
	if _, err := os.Stat(artifact); !os.IsNotExist(err) {
		t.Fatal("extracted before verification")
	}
	if err := get(fmt.Sprintf("%x", sha256.Sum256(data.Bytes()))); err != nil {
		t.Fatal(err)
	}
	got, err := os.ReadFile(artifact)
	if err != nil || string(got) != text {
		t.Fatal(string(got), err)
	}
}

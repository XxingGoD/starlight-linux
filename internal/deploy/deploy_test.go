package deploy

import (
	"os"
	"path/filepath"
	"syscall"
	"testing"
)

func TestTransactionFailurePreservesOriginals(t *testing.T) {
	root := t.TempDir()
	p := func(s string) string { return filepath.Join(root, s) }
	if err := os.WriteFile(p("source"), []byte("new"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(p("first"), []byte("before"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := syscall.Mkfifo(p("fifo"), 0600); err != nil {
		t.Fatal(err)
	}
	if _, err := Apply(p("state"), []Entry{{p("source"), p("first")}, {p("source"), p("fifo")}}, "copy"); err == nil {
		t.Fatal("replaced fifo")
	}
	data, err := os.ReadFile(p("first"))
	if err != nil || string(data) != "before" {
		t.Fatal("failed to undo first replacement", err)
	}
	if err := os.Symlink(root, p("redirect")); err != nil {
		t.Fatal(err)
	}
	if _, err := Apply(p("state"), []Entry{{p("source"), p("redirect/first")}}, "link"); err == nil {
		t.Fatal("followed redirected parent")
	}
}

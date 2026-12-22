package packages

import (
	"slices"
	"strings"
	"testing"
)

func TestDependencyGraph(t *testing.T) {
	t.Setenv("PATH", t.TempDir())
	items := []Item{{ID: "a", Deps: []string{"b", "c"}}, {ID: "b", Deps: []string{"c"}}, {ID: "c"}}
	steps, err := Plan(items, "arch", []string{"a", "c"})
	if err != nil {
		t.Fatal(err)
	}
	var ids []string
	for _, s := range steps {
		ids = append(ids, s.Item.ID)
	}
	if !slices.Equal(ids, []string{"c", "b", "a"}) {
		t.Fatal(ids)
	}
	items[2].Deps = []string{"a"}
	if _, err := Plan(items, "arch", []string{"a"}); err == nil {
		t.Fatal("cycle accepted")
	}
}
func TestMissingPackages(t *testing.T) {
	t.Setenv("PATH", t.TempDir())
	items, err := Catalog()
	if err != nil {
		t.Fatal(err)
	}
	for _, distro := range []string{"debian", "ubuntu", "arch", "fedora"} {
		steps, err := Plan(items, distro, []string{"fd", "neovim"})
		if err != nil {
			t.Fatal(err)
		}
		_, pkg := steps[0].Item.native(distro)
		if (pkg == "fd-find") != (distro != "arch") {
			t.Fatal(distro, pkg)
		}
		if distro == "ubuntu" && steps[1].Item.hasRelease() && !strings.HasPrefix(steps[1].Source, "GitHub (SHA256)") {
			t.Fatal("old archive Neovim chosen")
		}
	}
	if compatibleNvim("NVIM v0.11.9") || !compatibleNvim("NVIM v0.13.0\nBuild type: Release") {
		t.Fatal("Neovim version gate")
	}
}

package ui

import (
	tea "github.com/charmbracelet/bubbletea"
	"github.com/charmbracelet/x/ansi"
	"slices"
	"strings"
	"testing"
)

func TestFilteredSelection(t *testing.T) {
	m := newModel("Fedora", []Option{{ID: "age", Category: "security", Name: "age"}, {ID: "kitty", Category: "terminal", Name: "Kitty"}}, []string{"fish"}, Selection{}, false)
	m.Update(tea.KeyMsg{Type: tea.KeyRunes, Runes: []rune("/网络安全")})
	m.key("enter")
	m.key("a")
	m.key("ctrl+u")
	m.key("tab")
	m.key(" ")
	if !slices.Equal(m.software.ids(), []string{"age"}) || !slices.Equal(m.profiles.ids(), []string{"fish"}) {
		t.Fatal("selection leaked between filtered results or tabs")
	}
	for _, w := range []int{28, 42, 54, 80, 120} {
		m.Update(tea.WindowSizeMsg{Width: w, Height: 20})
		for _, line := range strings.Split(m.View(), "\n") {
			if ansi.StringWidth(line) > w || strings.Contains(line, "\x1b") {
				t.Fatalf("invalid plain row at width %d: %q", w, line)
			}
		}
	}
}

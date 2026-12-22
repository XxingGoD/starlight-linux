package ui

import (
	"slices"
	"strings"
	"unicode"
	"unicode/utf8"

	tea "github.com/charmbracelet/bubbletea"
)

type Option struct {
	ID, Name, Category, Description string
	Installed                       bool
}

type Selection struct {
	Packages, Configs []string
}

// Choose only collects intent. The caller owns plan review and execution.
func Choose(system string, options []Option, configs []string, initial Selection, color bool) (Selection, error) {
	m := newModel(system, options, configs, initial, color)
	if _, err := tea.NewProgram(m, tea.WithAltScreen()).Run(); err != nil {
		return Selection{}, err
	}
	if !m.review {
		return Selection{}, nil
	}
	return Selection{Packages: m.software.ids(), Configs: m.profiles.ids()}, nil
}

var categoryNames = map[string]string{
	"": "全部软件", "base": "基础工具", "terminal": "终端工具", "development": "开发环境",
	"editors": "编辑器", "security": "网络安全", "multimedia": "多媒体", "office": "办公软件",
}

func category(id string) string {
	if name, ok := categoryNames[id]; ok {
		return name
	}
	return id
}

var profileNames = map[string][2]string{
	"fish":     {"Fish", "交互式 Shell 配置"},
	"starship": {"Starship", "命令行提示符"},
	"kitty":    {"Kitty", "终端模拟器配置"},
	"tmux":     {"tmux", "终端复用与会话管理"},
	"yazi":     {"Yazi", "终端文件管理器配置"},
	"neovim":   {"Neovim", "代码编辑器配置"},
	"nvim":     {"Neovim", "代码编辑器配置"},
}

type list struct {
	items   []Option
	visible []int
	cursor  int
	checked map[string]bool
}

func newList(items []Option, initial []string) list {
	l := list{items: items, visible: make([]int, len(items)), checked: make(map[string]bool)}
	for i, item := range items {
		l.visible[i] = i
		if slices.Contains(initial, item.ID) {
			l.checked[item.ID] = true
		}
	}
	return l
}

func (l *list) ids() []string {
	var ids []string
	for _, item := range l.items {
		if l.checked[item.ID] {
			ids = append(ids, item.ID)
		}
	}
	return ids
}

func (l *list) set(id string, selected bool) {
	if selected {
		l.checked[id] = true
	} else {
		delete(l.checked, id)
	}
}

func (l *list) toggleVisible() {
	selectAll := slices.ContainsFunc(l.visible, func(i int) bool { return !l.checked[l.items[i].ID] })
	for _, i := range l.visible {
		l.set(l.items[i].ID, selectAll)
	}
}

type model struct {
	system                        string
	software, profiles            list
	categories, searchText        []string
	group                         int
	query                         string
	inProfiles, searching, review bool
	width, height                 int
	color                         bool
	banner                        string
}

func newModel(system string, options []Option, configs []string, initial Selection, color bool) *model {
	profiles := make([]Option, len(configs))
	for i, id := range configs {
		name, ok := profileNames[id]
		if !ok {
			name = [2]string{id, "个人配置"}
		}
		profiles[i] = Option{ID: id, Name: name[0], Description: name[1]}
	}
	m := &model{
		system: clean(system), color: useColor(color),
		software: newList(options, initial.Packages), profiles: newList(profiles, initial.Configs),
		categories: []string{""}, searchText: make([]string, len(options)),
	}
	m.inProfiles = len(options) == 0
	for i, item := range options {
		if !slices.Contains(m.categories, item.Category) {
			m.categories = append(m.categories, item.Category)
		}
		m.searchText[i] = strings.ToLower(strings.Join([]string{item.ID, item.Name, item.Description, item.Category, category(item.Category)}, " "))
	}
	return m
}

func clean(text string) string {
	return strings.Map(func(r rune) rune {
		if unicode.IsControl(r) {
			return -1
		}
		return r
	}, text)
}

func (m *model) filter() {
	l := &m.software
	l.cursor, l.visible = 0, l.visible[:0]
	group := m.categories[m.group]
	query := strings.ToLower(strings.TrimSpace(m.query))
	for i, item := range l.items {
		if (group == "" || item.Category == group) && strings.Contains(m.searchText[i], query) {
			l.visible = append(l.visible, i)
		}
	}
}

func (m *model) current() *list {
	if m.inProfiles {
		return &m.profiles
	}
	return &m.software
}

func (m *model) Init() tea.Cmd { return nil }

func (m *model) Update(msg tea.Msg) (tea.Model, tea.Cmd) {
	switch msg := msg.(type) {
	case tea.WindowSizeMsg:
		m.width, m.height = msg.Width, msg.Height
		w := m.width
		if m.height < 16 {
			w = min(w, len("STARLIGHT"))
		}
		m.banner = Banner(w, m.color)
	case tea.KeyMsg:
		if msg.Type == tea.KeyEsc || msg.Type == tea.KeyCtrlC {
			return m, tea.Quit
		}
		if msg.Type == tea.KeyRunes {
			// A single read can contain the shortcut followed by the whole query.
			for i, r := range msg.Runes {
				if m.searching {
					m.query += clean(string(msg.Runes[i:]))
					m.filter()
					break
				}
				if msg.Paste || msg.Alt {
					break
				}
				if m.key(string(r)) {
					return m, tea.Quit
				}
			}
		} else if m.key(msg.String()) {
			return m, tea.Quit
		}
	}
	return m, nil
}

func (m *model) key(key string) bool {
	if m.searching {
		switch key {
		case "enter", "down":
			m.searching = false
			return false
		case "backspace", "ctrl+h":
			_, n := utf8.DecodeLastRuneInString(m.query)
			m.query = m.query[:len(m.query)-n]
		case "ctrl+u":
			m.query = ""
		case " ":
			m.query += " "
		default:
			return false
		}
		m.filter()
		return false
	}

	l := m.current()
	switch key {
	case "q":
		return true
	case "enter":
		m.review = len(m.software.checked)+len(m.profiles.checked) > 0
		return m.review
	case "tab", "shift+tab":
		if len(m.software.items) > 0 && len(m.profiles.items) > 0 {
			m.inProfiles = !m.inProfiles
		}
	case "up", "k":
		l.cursor = max(0, l.cursor-1)
	case "down", "j":
		l.cursor = max(0, min(l.cursor+1, len(l.visible)-1))
	case "home":
		l.cursor = 0
	case "end":
		l.cursor = max(0, len(l.visible)-1)
	case " ":
		if len(l.visible) > 0 {
			id := l.items[l.visible[l.cursor]].ID
			l.set(id, !l.checked[id])
		}
	case "a":
		l.toggleVisible()
	case "/":
		if !m.inProfiles {
			m.searching = true
		}
	case "ctrl+u":
		if !m.inProfiles {
			m.query = ""
			m.filter()
		}
	case "left", "h", "right", "l":
		if !m.inProfiles {
			delta := 1
			if key == "left" || key == "h" {
				delta = -1
			}
			m.group = (m.group + delta + len(m.categories)) % len(m.categories)
			m.filter()
		}
	}
	return false
}

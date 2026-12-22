package ui

import (
	"fmt"
	"strings"

	"github.com/charmbracelet/lipgloss"
	"github.com/charmbracelet/x/ansi"
)

var (
	accent = lipgloss.NewStyle().Bold(true).Foreground(lipgloss.Color("81"))
	violet = lipgloss.NewStyle().Bold(true).Foreground(lipgloss.Color("141"))
	green  = lipgloss.NewStyle().Foreground(lipgloss.Color("79"))
	muted  = lipgloss.NewStyle().Foreground(lipgloss.Color("245"))
	button = lipgloss.NewStyle().Bold(true).Foreground(lipgloss.Color("17")).Background(lipgloss.Color("81"))
)

func (m *model) paint(style lipgloss.Style, text string) string {
	if !m.color {
		return text
	}
	return style.Render(text)
}

// align keeps the right-hand status readable even for long names and CJK text.
func align(left, right string, width int) string {
	space := width - lipgloss.Width(right)
	left = ansi.Truncate(left, max(0, space-1), "…")
	return left + strings.Repeat(" ", max(0, space-lipgloss.Width(left))) + right
}

func (m *model) tabs(width int) string {
	a, b := "软件中心", "个人配置"
	if width < 34 {
		a, b = "软件", "配置"
	}
	a = fmt.Sprintf("%s %d", a, len(m.software.checked))
	b = fmt.Sprintf("%s %d", b, len(m.profiles.checked))
	if len(m.software.items) == 0 {
		return m.paint(accent, "[ "+b+" ]")
	}
	if len(m.profiles.items) == 0 {
		return m.paint(accent, "[ "+a+" ]")
	}
	if m.inProfiles {
		return "  " + a + "    " + m.paint(accent, "[ "+b+" ]")
	}
	return m.paint(accent, "[ "+a+" ]") + "    " + b
}

func (m *model) filterLine(width int, sidebar bool) string {
	l := m.current()
	n := len(l.visible)
	position := fmt.Sprintf("%d/%d", min(n, l.cursor+1), n)
	line := "各项配置可独立勾选"
	if !m.inProfiles {
		label := ""
		if !sidebar {
			label = m.paint(violet, category(m.categories[m.group])) + "  "
		}
		query := m.query
		if m.searching {
			query += "▏"
		} else if query == "" {
			query = "搜索软件、分类或描述"
		}
		line = label + m.paint(accent, "/ ")
		if excess := lipgloss.Width(line+query+position) + 1 - width; excess > 0 && m.searching {
			query = ansi.TruncateLeft(query, excess+1, "…")
		}
		line += query
	}
	return align(line, m.paint(muted, position), width)
}

func (m *model) categoryRow(i int) string {
	label := ""
	if i < len(m.categories) {
		label = "  " + category(m.categories[i])
		if i == m.group {
			label = m.paint(violet, "› "+category(m.categories[i]))
		}
	}
	return align(label, m.paint(muted, "│"), 15) + "  "
}

func (m *model) row(index, width int) string {
	l := m.current()
	if len(l.visible) == 0 && index == 0 {
		if m.inProfiles {
			return "暂无可用配置"
		}
		return "没有匹配的软件"
	}
	if index >= len(l.visible) {
		return ""
	}
	item := l.items[l.visible[index]]
	pointer, box := "  ", "[ ] "
	if l.checked[item.ID] {
		box = m.paint(green, "[x] ")
	}
	name := item.Name
	if index == l.cursor {
		pointer = m.paint(accent, "› ")
		name = m.paint(accent, name)
	}
	status := ""
	if !m.inProfiles {
		status = m.paint(muted, "未安装")
		if item.Installed {
			status = m.paint(green, "已安装")
		}
	}
	label := pointer + box + name
	if width >= 46 {
		column := min(30, width/3+4)
		label = align(label, "", column) + " " + m.paint(muted, item.Description)
	}
	return align(label, status, width)
}

func (m *model) legend(width int) []string {
	if m.searching {
		return []string{"Enter 返回列表 Ctrl+U 清空"}
	}
	move := "↑↓移动 空格选择 Tab切换"
	filter := "←→分类 /搜索 a全选/取消"
	if m.inProfiles {
		filter = "a 全选/取消"
	} else if m.query != "" {
		filter = "←→分类 /搜 a全选 ^U清空"
	}
	if width >= 72 {
		if !m.inProfiles {
			filter = "←→ 分类  / 搜索  a 全选/取消当前结果"
			if m.query != "" {
				filter = "←→ 分类  / 搜索  Ctrl+U 清空  a 全选/取消"
			}
		}
		return []string{"↑↓ 移动  空格 选择  Tab 切换  " + filter}
	}
	return []string{move, filter}
}

func (m *model) reviewLine(width int) string {
	label := "[Enter 查看计划]"
	if m.searching {
		label = "[ 搜索中 ]"
	} else if len(m.software.checked)+len(m.profiles.checked) > 0 {
		label = m.paint(button, label)
	} else {
		label = m.paint(muted, label)
	}
	if width >= 48 && !m.searching {
		hint := "确认计划后才会执行"
		if len(m.software.checked)+len(m.profiles.checked) == 0 {
			hint = "请先勾选软件或配置"
		}
		label += "  " + m.paint(muted, hint)
	}
	return align(label, "Esc 取消", width)
}

func (m *model) View() string {
	if m.width < 26 || m.height < 9 {
		return ansi.Truncate("请放大终端 · Esc 取消", max(0, m.width), "")
	}
	w := min(m.width, 112)
	margin := strings.Repeat(" ", (m.width-w)/2)
	var lines []string
	if m.height >= 11 {
		pad := strings.Repeat(" ", (w-lipgloss.Width(m.banner))/2)
		for _, s := range strings.Split(m.banner, "\n") {
			lines = append(lines, pad+s)
		}
		if m.height >= 21 {
			lines = append(lines, "")
		}
	}
	tabs, system := m.tabs(w), m.paint(violet, "系统  ")+m.system
	if w < 54 {
		lines = append(lines, ansi.Truncate(system, w, "…"), tabs)
	} else {
		lines = append(lines, align(tabs, ansi.Truncate(system, w-34, "…"), w))
	}

	l := m.current()
	hints := m.legend(w)
	detail := w < 46 && m.height >= 13
	// Reserve filter, two dividers and the review bar before paging the list.
	rows := m.height - len(lines) - len(hints) - 4
	if detail {
		rows--
	}
	sidebar := !m.inProfiles && w >= 74 && rows >= len(m.categories)
	rule := m.paint(muted, strings.Repeat("─", w))
	lines = append(lines, m.filterLine(w, sidebar), rule)
	start := min(max(0, l.cursor-rows/2), max(0, len(l.visible)-rows))
	for i := range rows {
		if sidebar {
			lines = append(lines, m.categoryRow(i)+m.row(start+i, w-17))
		} else {
			lines = append(lines, m.row(start+i, w))
		}
	}
	lines = append(lines, rule)
	if detail {
		text := ""
		if len(l.visible) > 0 {
			text = l.items[l.visible[l.cursor]].Description
		}
		lines = append(lines, m.paint(muted, ansi.Truncate(text, w, "…")))
	}
	for _, hint := range hints {
		lines = append(lines, ansi.Truncate(hint, w, "…"))
	}
	lines = append(lines, m.reviewLine(w))
	return margin + strings.Join(lines, "\n"+margin)
}

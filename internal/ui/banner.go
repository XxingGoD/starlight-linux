package ui

import (
	"os"
	"strings"
)

func useColor(enabled bool) bool {
	return enabled && os.Getenv("NO_COLOR") == ""
}

// Banner renders the full mark when it fits, otherwise a one-line wordmark.
// Use explicit SGR here so the CLI can request color independently of stdout.
func Banner(width int, color bool) string {
	if width <= 0 {
		return ""
	}
	const word = "STARLIGHT"
	glyphs := [3][len(word)]string{
		{"█▀▀▀▀", "▀▀█▀▀", "█▀▀▀█", "█▀▀▀█", "█    ", "▀▀█▀▀", "█▀▀▀▀", "█   █", "▀▀█▀▀"},
		{"▀▀▀▀█", "  █  ", "█▀▀▀█", "█▀█▀▀", "█    ", "  █  ", "█ ▀▀█", "█▀▀▀█", "  █"},
		{"▄▄▄▄█", "  █  ", "█   █", "█  ▀▄", "█▄▄▄▄", "▄▄█▄▄", "█▄▄▄█", "█   █", "  █"},
	}
	gradient := [...]string{"51", "45", "39", "75", "69", "105", "99", "141", "135"}
	color = useColor(color)
	compact := width < 6*len(word)-1
	var out strings.Builder
	for i, row := range glyphs {
		if i > 0 {
			out.WriteByte('\n')
		}
		for j, glyph := range row {
			if j >= width {
				break
			}
			if !compact && j > 0 {
				out.WriteByte(' ')
			}
			if color {
				out.WriteString("\x1b[38;5;" + gradient[j] + "m")
			}
			if compact {
				out.WriteByte(word[j])
			} else {
				out.WriteString(glyph)
			}
		}
		if color {
			out.WriteString("\x1b[0m")
		}
		if compact {
			break
		}
	}
	return out.String()
}

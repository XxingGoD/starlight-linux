package main

import (
	"context"
	"fmt"
	"os"
	"os/signal"
	"slices"
	"strings"
	"syscall"

	"github.com/XxingGoD/starlight-linux/internal/deploy"
	"github.com/XxingGoD/starlight-linux/internal/packages"
	"github.com/XxingGoD/starlight-linux/internal/presets"
	"github.com/XxingGoD/starlight-linux/internal/ui"
	"github.com/spf13/cobra"
)

const version = "0.4.0"

type options struct {
	profile, category, mode       string
	configs                       []string
	yes, dry, bootstrap, oneClick bool
}

func main() {
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	if err := command().ExecuteContext(ctx); err != nil {
		fmt.Fprintln(os.Stderr, "starlight:", err)
		os.Exit(1)
	}
}

func command() *cobra.Command {
	root := &cobra.Command{Use: "starlight", Version: version, Short: "跨发行版软件中心与终端配置向导", SilenceErrors: true, SilenceUsage: true,
		Long: `Starlight Linux · 跨发行版终端环境安装器

无参数运行进入交互向导。软件和个人配置分开选择；默认不改登录 Shell。
支持 Arch、Ubuntu、Debian、Fedora。其他 Linux 可离线部署配置。
预设：minimal 基础工具；terminal 终端工具和配置；personal 额外包含 Kitty 和 Neovim。
--one-click 等同于 setup --profile personal --bootstrap --yes。
个人配置将备份后替换对应文件或目录；恢复不会卸载软件或删除插件数据。`,
		Example: `  starlight
  starlight plan --profile personal
  starlight apps --category security
  starlight search 文件
  starlight install fd rg lazygit --yes
  starlight config fish starship --mode copy
  starlight setup --profile personal --bootstrap
  starlight apply my.toml --dry-run
  starlight backups
  starlight restore latest`,
	}
	root.CompletionOptions.DisableDefaultCmd = true
	var noColor bool
	root.PersistentFlags().BoolVar(&noColor, "no-color", false, "关闭彩色输出（也可设置 NO_COLOR）")
	root.PersistentPreRunE = func(_ *cobra.Command, _ []string) error {
		if noColor {
			return os.Setenv("NO_COLOR", "1")
		}
		return nil
	}
	for _, spec := range []struct{ use, short string }{
		{"starlight", root.Short}, {"setup [软件…]", "组合安装软件和配置，默认打开向导"},
		{"plan [软件…]", "只读预览软件来源、依赖及配置目标"},
		{"apps", "按分类选择并安装软件"}, {"install 软件…", "安装指定软件及其依赖"},
		{"config [配置…]", "只部署个人配置：" + strings.Join(presets.Names(), "、")},
		{"apply 文件.toml", "应用清单：packages / configs 字符串数组，可选 mode、bootstrap"},
	} {
		opt := options{}
		cmd := root
		if spec.use != "starlight" {
			cmd = &cobra.Command{Use: spec.use, Short: spec.short}
			root.AddCommand(cmd)
		}
		name := cmd.Name()
		if name == "starlight" || name == "apps" {
			cmd.Args = cobra.NoArgs
		}
		if name == "apply" {
			cmd.Args = cobra.ExactArgs(1)
		}
		if name == "install" {
			cmd.Args = cobra.MinimumNArgs(1)
		}
		f := cmd.Flags()
		if name != "plan" {
			f.BoolVarP(&opt.yes, "yes", "y", false, "按显示的计划执行，无需确认")
			f.BoolVar(&opt.dry, "dry-run", false, "只预览，不联网、不写入")
		} else {
			opt.dry = true
		}
		if name != "apps" && name != "install" && name != "apply" {
			f.StringVar(&opt.mode, "mode", "link", "配置部署方式：link 或 copy")
			if name != "config" {
				f.StringVar(&opt.profile, "profile", "", "minimal / terminal / personal")
				f.StringSliceVar(&opt.configs, "configs", nil, "附加配置，例如 fish,kitty")
				f.BoolVar(&opt.bootstrap, "bootstrap", false, "初始化个人 Neovim 插件、工具链和系统依赖（需选 neovim 配置）")
				f.BoolVar(&opt.oneClick, "one-click", false, "一键部署 personal 并初始化 Neovim")
			}
		}
		if name == "apps" || name == "plan" || name == "setup" || name == "starlight" {
			f.StringVar(&opt.category, "category", "", "限定选择范围；plan 预览整个分类")
		}
		cmd.RunE = func(cmd *cobra.Command, args []string) error {
			if name == "starlight" && !interactive() && !cmd.Flags().Changed("profile") && !opt.oneClick && len(opt.configs) == 0 {
				return cmd.Help()
			}
			sys, err := detect()
			if err != nil {
				return err
			}
			return setup(cmd.Context(), sys, name, opt, args)
		}
	}
	search := &cobra.Command{Use: "search [关键词]", Aliases: []string{"list"}, Short: "搜索软件名称、描述和分类；不带参数列出全部", Args: cobra.MaximumNArgs(1)}
	var category string
	search.Flags().StringVar(&category, "category", "", "只展示指定分类（例如 security）")
	search.RunE = func(_ *cobra.Command, args []string) error {
		sys, err := detect()
		if err != nil {
			return err
		}
		if err = addBin(sys.bin); err != nil {
			return err
		}
		all, err := packages.Catalog()
		if err != nil {
			return err
		}
		items, err := filter(all, category, strings.Join(args, ""))
		if err != nil {
			return err
		}
		for _, item := range items {
			mark := " "
			if item.Installed() {
				mark = "✓"
			}
			fmt.Printf("[%s] %-14s %-16s %s · %s\n", mark, item.Category, item.ID, item.Name, item.Description)
		}
		return nil
	}
	root.AddCommand(search, &cobra.Command{Use: "system", Short: "检查当前发行版、桌面会话和管理目录", Args: cobra.NoArgs, RunE: func(_ *cobra.Command, _ []string) error {
		s, err := detect()
		if err != nil {
			return err
		}
		fmt.Println(ui.Banner(width(), colors()))
		fmt.Printf("  %s\n  配置源  %s\n  状态    %s\n  命令    %s\n", s, s.data, s.state, s.bin)
		return nil
	}}, &cobra.Command{Use: "backups", Short: "列出可恢复的配置备份", Args: cobra.NoArgs, RunE: func(_ *cobra.Command, _ []string) error {
		s, err := detect()
		if err != nil {
			return err
		}
		ids, err := deploy.List(s.state)
		if err != nil {
			return err
		}
		if len(ids) == 0 {
			fmt.Println("暂无可恢复的配置备份。")
		}
		for _, id := range ids {
			fmt.Println(id)
		}
		return nil
	}})
	var yes bool
	restore := &cobra.Command{Use: "restore [latest|备份ID]", Aliases: []string{"rollback"}, Short: "恢复上一次或指定的配置备份；不卸载软件", Args: cobra.MaximumNArgs(1), RunE: func(_ *cobra.Command, args []string) error {
		s, err := detect()
		if err != nil {
			return err
		}
		ids, err := deploy.List(s.state)
		if err != nil {
			return err
		}
		if len(ids) == 0 {
			return fmt.Errorf("暂无可恢复的配置备份")
		}
		id := ids[0]
		if len(args) == 1 && args[0] != "latest" {
			id = args[0]
		}
		if !slices.Contains(ids, id) {
			return fmt.Errorf("没有可恢复的备份：%s", id)
		}
		fmt.Println("恢复配置：", id)
		ok, err := confirm(yes)
		if err != nil || !ok {
			return err
		}
		return locked(s.state, func() error {
			if err := deploy.Restore(s.state, id); err != nil {
				return err
			}
			fmt.Println("配置已恢复。当前内容另存于备份记录中。")
			return nil
		})
	}}
	restore.Flags().BoolVarP(&yes, "yes", "y", false, "无需再次确认")
	root.AddCommand(restore)
	return root
}

func addBin(dir string) error {
	if !strings.ContainsRune(dir, os.PathListSeparator) {
		return os.Setenv("PATH", dir+":"+os.Getenv("PATH"))
	}
	return fmt.Errorf("命令目录不能包含冒号：%q", dir)
}

func filter(items []packages.Item, category, query string) ([]packages.Item, error) {
	var found []packages.Item
	for _, item := range items {
		if category != "" && item.Category != category {
			continue
		}
		if query != "" && !strings.Contains(strings.ToLower(strings.Join([]string{item.ID, item.Name, item.Category, item.Description}, " ")), strings.ToLower(query)) {
			continue
		}
		found = append(found, item)
	}
	if len(found) == 0 {
		return nil, fmt.Errorf("没有匹配的软件（分类 %q，搜索 %q）", category, query)
	}
	return found, nil
}

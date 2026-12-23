import traceback
import weakref
from typing import Dict, List, Optional

import ida_bytes
import ida_funcs
import ida_ida
import ida_kernwin
import ida_lines
import ida_name
import idaapi
import pypcode

NAME = "idapcode"

__version__ = "1.1.2"

HELP_MESSAGE = "Toggle live P-Code for the current disassembly selection"
COMMENT_MESSAGE = HELP_MESSAGE
WANTED_KEY = "Ctrl+Alt+S"

DEBUG = False

_LANGUAGES = None


def _get_languages() -> Dict[str, object]:
    """Build the pypcode language table once per IDA process."""
    global _LANGUAGES
    if _LANGUAGES is None:
        _LANGUAGES = {
            lang.id: lang
            for arch in pypcode.Arch.enumerate()
            for lang in arch.languages
        }
    return _LANGUAGES


# -----------------------------------------------------------------------
class FuncPcode:
    """Helper class for getting p-code for a function"""

    def __init__(self, addr: int) -> None:
        self._addr: int = addr
        self._func_pcode: Optional[List[str]] = None
        self._func_name: Optional[str] = None
        self._line_addresses: List[Optional[int]] = []
        self._line_by_address: Dict[int, int] = {}
        self._code: Optional[bytes] = None

        # adopted from
        # https://github.com/cseagle/blc/blob/b1447562a3598fd411224dfc24b970cf53ca7c94/plugin.cc#L516
        self._proc_map: Dict[int, str] = dict()
        self._proc_map[idaapi.PLFM_6502] = "6502"
        self._proc_map[idaapi.PLFM_68K] = "68000"
        self._proc_map[idaapi.PLFM_6800] = "6805"
        self._proc_map[idaapi.PLFM_8051] = "8051"
        self._proc_map[idaapi.PLFM_ARM] = "ARM"
        self._proc_map[idaapi.PLFM_AVR] = "avr8"
        self._proc_map[idaapi.PLFM_CR16] = "CR16"
        self._proc_map[idaapi.PLFM_DALVIK] = "Dalvik"
        self._proc_map[idaapi.PLFM_JAVA] = "JVM"
        self._proc_map[idaapi.PLFM_MIPS] = "MIPS"
        self._proc_map[idaapi.PLFM_HPPA] = "pa-risc"
        self._proc_map[idaapi.PLFM_PIC] = "PIC"
        self._proc_map[idaapi.PLFM_PPC] = "PowerPC"
        self._proc_map[idaapi.PLFM_SPARC] = "sparc"
        self._proc_map[idaapi.PLFM_MSP430] = "TI_MSP430"
        self._proc_map[idaapi.PLFM_TRICORE] = "tricore"
        self._proc_map[idaapi.PLFM_386] = "x86"
        self._proc_map[idaapi.PLFM_Z80] = "Z80"

    def _inf_is_64bit(self) -> bool:
        return ida_ida.inf_is_64bit()

    def _inf_is_32bit(self) -> bool:
        return ida_ida.inf_is_32bit_exactly()

    def _get_app_bittness(self) -> int:
        if self._inf_is_64bit():
            return 64
        elif self._inf_is_32bit():
            return 32
        return 16

    def _inf_is_be(self) -> bool:
        return ida_ida.inf_is_be()

    def _get_proc_id(self) -> int:
        return idaapi.ph_get_id()

    def _get_proc(self) -> Optional[str]:
        proc_id = self._get_proc_id()
        if proc_id not in self._proc_map:
            return None

        return self._proc_map[proc_id]

    def _get_endian(self) -> str:
        if self._inf_is_be():
            return "BE"
        return "LE"

    def _get_sleigh_id(self) -> Optional[str]:
        """Get sleigh language id string"""

        proc = self._get_proc()
        if proc is None:
            return None

        endian = self._get_endian()

        # adapted from
        # https://github.com/cseagle/blc/blob/b1447562a3598fd411224dfc24b970cf53ca7c94/plugin.cc#L637
        sleigh = f"{proc}:{endian}"
        proc_id = self._get_proc_id()
        if proc_id == idaapi.PLFM_6502:
            return f"{sleigh}:16:default"
        elif proc_id == idaapi.PLFM_68K:
            return f"{sleigh}:32:default"
        elif proc_id == idaapi.PLFM_6800:
            return f"{sleigh}:8:default"
        elif proc_id == idaapi.PLFM_8051:
            return f"{sleigh}:16:default"
        elif proc_id == idaapi.PLFM_ARM:
            if self._inf_is_64bit():
                return f"AARCH64:{endian}:64:v8A"
            return f"{sleigh}:32:v7"
        elif proc_id == idaapi.PLFM_AVR:
            if self._get_app_bittness() == 32:
                return f"avr32:{endian}:32:default"
            elif self._get_app_bittness() == 16:
                return f"{sleigh}:16:default"
            return sleigh
        elif proc_id == idaapi.PLFM_CR16:
            return f"{sleigh}:16:default"
        elif proc_id == idaapi.PLFM_DALVIK:
            return f"{sleigh}:32:default"
        elif proc_id == idaapi.PLFM_JAVA:
            return f"{sleigh}:32:default"
        elif proc_id == idaapi.PLFM_MIPS:
            abi = idaapi.get_abi_name()
            if abi and ("n32" in abi):
                return f"{sleigh}:64:64-32addr"
            elif self._inf_is_64bit():
                return f"{sleigh}:64:default"
            elif self._inf_is_32bit():
                return f"{sleigh}:32:default"
            return sleigh
        elif proc_id == idaapi.PLFM_HPPA:
            return f"{sleigh}:32:default"
        elif proc_id == idaapi.PLFM_PIC:
            return sleigh
        elif proc_id == idaapi.PLFM_PPC:
            abi = idaapi.get_abi_name()
            if abi and ("xbox" in abi):
                return f"{sleigh}:64:A2ALT-32addr"
            elif self._inf_is_64bit():
                return f"{sleigh}:64:default"
            elif self._inf_is_32bit():
                return f"{sleigh}:32:default"
            return sleigh
        elif proc_id == idaapi.PLFM_SPARC:
            if self._inf_is_64bit():
                return f"{sleigh}:64:default"
            elif self._inf_is_32bit():
                return f"{sleigh}:32:default"
            return sleigh
        elif proc_id == idaapi.PLFM_MSP430:
            return f"{sleigh}:16:default"
        elif proc_id == idaapi.PLFM_TRICORE:
            return f"{sleigh}:32:default"
        elif proc_id == idaapi.PLFM_386:
            bittness = self._get_app_bittness()
            sleigh += f":{str(bittness)}"
            if bittness == 16:
                return f"{sleigh}:Real Mode"
            return f"{sleigh}:default"
        elif proc_id == idaapi.PLFM_Z80:
            return sleigh
        return None

    def _get_func_name(self) -> str:
        """Get function name"""
        f = ida_funcs.get_func(self._addr)
        if f is None:
            return "invalid"

        return ida_name.get_name(f.start_ea)

    def _get_func_bytes(self) -> bytes:
        """Get function bytes"""
        f = ida_funcs.get_func(self._addr)
        if f is None:
            return bytes()

        return ida_bytes.get_bytes(f.start_ea, f.end_ea - f.start_ea)

    def _get_pcode(self) -> list:
        """Get P-Code lines"""
        func = ida_funcs.get_func(self._addr)
        if func is None:
            print(f"[{NAME}] invalid function at {self._addr:#x}")
            return list()

        code = self._get_func_bytes()

        if code is None:
            return list()
        self._code = code

        # get sleigh id
        sleigh_id = self._get_sleigh_id()
        if sleigh_id is None:
            return list()

        if DEBUG:
            print(f"[{NAME}] using sleigh id: {sleigh_id}")

        # Translate to P-Code. Keep language enumeration out of the hot path:
        # the live view can receive several callbacks for one mouse click.
        try:
            langs = _get_languages()
        except Exception as exc:
            print(f"[{NAME}] failed to enumerate Sleigh languages: {exc}")
            if DEBUG:
                traceback.print_exc()
            return list()
        if sleigh_id not in langs:
            print(f"[{NAME}] unsupported Sleigh language: {sleigh_id}")
            return list()

        try:
            ctx = pypcode.Context(langs[sleigh_id])
            tx = ctx.translate(buf=code, base_address=func.start_ea)
        except Exception as exc:
            print(f"[{NAME}] failed to translate {self.func_name}: {exc}")
            if DEBUG:
                traceback.print_exc()
            return list()

        pcode_lines = list()
        self._line_addresses = []
        self._line_by_address = {}

        for op in tx.ops:
            # process IMARK operation which used to identify machine
            # instructions corresponding to a translation
            if op.opcode == pypcode.OpCode.IMARK:
                addr = op.inputs[0].offset

                try:
                    dx = ctx.disassemble(code[addr - func.start_ea :], addr)
                except Exception as exc:
                    if DEBUG:
                        print(f"[{NAME}] failed to disassemble {addr:#x}: {exc}")
                    continue
                if not dx.instructions:
                    continue

                insn = dx.instructions[0]
                asm_prefix = ida_lines.COLSTR(
                    f"{addr:018X}", ida_lines.SCOLOR_PREFIX
                )
                asm_text = f"{insn.mnem.lower()} {insn.body.lower()}".strip()
                asm_insn = ida_lines.COLSTR(asm_text, ida_lines.SCOLOR_INSN)
                pcode_lines.append(f"{asm_prefix}  {asm_insn}")
                self._line_by_address[addr] = len(pcode_lines) - 1
                self._line_addresses.append(addr)

            else:
                # append the P-Code lines for all operations other than IMARK
                pcode_lines.append(f"  {pypcode.PcodePrettyPrinter.fmt_op(op)}")
                self._line_addresses.append(None)

        return pcode_lines

    def is_current(self, addr: int) -> bool:
        """Return whether this translation still describes the current function."""
        func = ida_funcs.get_func(addr)
        if func is None:
            return False

        if self._code is None:
            return False

        return (
            func.start_ea == self.start_ea
            and func.end_ea == self.end_ea
            and self._get_func_bytes() == self._code
        )

    @property
    def start_ea(self) -> int:
        func = ida_funcs.get_func(self._addr)
        return idaapi.BADADDR if func is None else func.start_ea

    @property
    def end_ea(self) -> int:
        func = ida_funcs.get_func(self._addr)
        return idaapi.BADADDR if func is None else func.end_ea

    @property
    def line_addresses(self) -> List[Optional[int]]:
        # Force translation so the address-to-line map is available.
        self.pcode
        return self._line_addresses

    def line_for_address(self, addr: int) -> Optional[int]:
        """Return the P-Code line for an instruction address, if available."""
        addresses = self.line_addresses
        exact = self._line_by_address.get(addr)
        if exact is not None:
            return exact

        previous = [
            (line_addr, line_no)
            for line_no, line_addr in enumerate(addresses)
            if line_addr is not None and line_addr <= addr
        ]
        return max(previous)[1] if previous else None

    @property
    def func_name(self) -> str:
        if self._func_name is None:
            self._func_name = self._get_func_name()
        return self._func_name

    @property
    def pcode(self) -> List[str]:
        if self._func_pcode is None:
            self._func_pcode = self._get_pcode()
        return self._func_pcode


# -----------------------------------------------------------------------
class pcodecv_t(ida_kernwin.simplecustviewer_t):
    def __init__(self, initial_ea: Optional[int] = None, on_close=None):
        ida_kernwin.simplecustviewer_t.__init__(self)
        self._initial_ea = initial_ea
        self._on_close = on_close
        self._fpcode: Optional[FuncPcode] = None
        self._current_ea: Optional[int] = None
        self._selected_line: Optional[int] = None
        self._line_addresses: List[Optional[int]] = []
        self._raw_lines: List[str] = []

    def Create(self, sn=None, use_colors=True):
        addr = self._initial_ea
        if addr is None:
            addr = ida_kernwin.get_screen_ea()
        self._use_colors = use_colors

        fpcode = FuncPcode(addr)
        if not fpcode.pcode:
            return False

        if not ida_kernwin.simplecustviewer_t.Create(self, "IDA P-Code (Live)"):
            return False

        self._fpcode = fpcode
        self._current_ea = addr
        self._render()

        return True

    def update(self, addr: int) -> bool:
        """Refresh the view for an address selected in an IDA disassembly view."""
        if self._fpcode is None:
            return False

        if not self._fpcode.is_current(addr):
            fpcode = FuncPcode(addr)
            if not fpcode.pcode:
                self._show_status("No P-Code available for the selected address")
                return False
            self._fpcode = fpcode
            self._current_ea = addr
            self._render()
            return True

        if self._current_ea == addr:
            return True

        self._current_ea = addr
        self._update_selection(self._fpcode.line_for_address(addr))
        return True

    def _show_status(self, message: str) -> None:
        self._raw_lines = [message]
        self._line_addresses = [None]
        self._selected_line = None
        self.ClearLines()
        self.AddLine(message)
        self.Refresh()

    def _render(self) -> None:
        if self._fpcode is None:
            return

        self._raw_lines = self._fpcode.pcode
        self._line_addresses = self._fpcode.line_addresses
        self._selected_line = self._fpcode.line_for_address(self._current_ea)

        self.ClearLines()
        self.AddLine(
            f"Function: {self._fpcode.func_name} "
            f"[{self._fpcode.start_ea:#x}, {self._fpcode.end_ea:#x})"
        )
        self.AddLine(
            f"Selected: {self._current_ea:#x}"
            if self._current_ea is not None
            else "Selected: <none>"
        )
        self.AddLine("")

        for line_no in range(len(self._raw_lines)):
            self.AddLine(self._format_line(line_no))

        self.Refresh()

    def _format_line(self, line_no: int) -> str:
        marker = "  "
        if line_no == self._selected_line:
            marker = ida_lines.COLSTR("=>", ida_lines.SCOLOR_CREF)
        return f"{marker} {self._raw_lines[line_no]}"

    def _update_selection(self, selected_line: Optional[int]) -> None:
        previous_line = self._selected_line
        self._selected_line = selected_line

        self.EditLine(
            1,
            f"Selected: {self._current_ea:#x}"
            if self._current_ea is not None
            else "Selected: <none>",
        )

        for line_no in {previous_line, selected_line}:
            if line_no is not None and 0 <= line_no < len(self._raw_lines):
                self.EditLine(line_no + 3, self._format_line(line_no))
        self.Refresh()

    def OnClick(self, shift):
        return True

    def OnDblClick(self, shift):
        return True

    def OnCursorPosChanged(self):
        pass

    def OnClose(self):
        if self._on_close is not None:
            self._on_close(self)

    def OnKeydown(self, vkey, _shift):
        if vkey == ida_kernwin.IK_ESCAPE:
            self.Close()
            return True
        return False

    def OnHint(self, _lineno):
        return (0, str())

    def Show(self, *args):
        return ida_kernwin.simplecustviewer_t.Show(self, *args)


class _LivePcodeHooks(ida_kernwin.UI_Hooks):
    """Refresh the P-Code view when IDA's current address changes."""

    def __init__(self, controller):
        ida_kernwin.UI_Hooks.__init__(self)
        self._controller = weakref.ref(controller)

    def _update(self, ea: int, widget=None, create=False):
        controller = self._controller()
        if controller is None:
            return

        if widget is None:
            widget = ida_kernwin.get_current_widget()
        if widget is None:
            return

        try:
            is_disassembly = (
                ida_kernwin.get_widget_type(widget) == ida_kernwin.BWN_DISASM
            )
        except Exception:
            is_disassembly = False

        if not is_disassembly:
            return

        controller.update(ea, create=create)

    def screen_ea_changed(self, ea, prev_ea):
        # Address changes caused by keyboard navigation and cross-references
        # are reported here, even when the mouse was not used.
        self._update(ea, create=False)

    def current_widget_changed(self, widget, prev_widget):
        if widget is not None:
            self._update(ida_kernwin.get_screen_ea(), widget, create=False)


class _LivePcodeViewHooks(ida_kernwin.View_Hooks):
    """Handle mouse clicks and cursor movement inside disassembly views."""

    def __init__(self, controller):
        ida_kernwin.View_Hooks.__init__(self)
        self._controller = weakref.ref(controller)

    def _update(self, view, create):
        controller = self._controller()
        if controller is None:
            return
        try:
            if ida_kernwin.get_widget_type(view) != ida_kernwin.BWN_DISASM:
                return
        except Exception:
            return
        controller.update(ida_kernwin.get_screen_ea(), create=create)

    def view_click(self, view, event):
        self._update(view, create=True)

    def view_curpos(self, view):
        self._update(view, create=False)


class PcodeController:
    """Own the live viewer and its hooks for the lifetime of the plugin."""

    def __init__(self):
        self.viewer: Optional[pcodecv_t] = None
        self._ui_hooks = _LivePcodeHooks(self)
        self._view_hooks = _LivePcodeViewHooks(self)
        self._started = False
        self._live_enabled = True

    def start(self):
        if self._started:
            return
        self._ui_hooks.hook()
        self._view_hooks.hook()
        self._started = True

    def stop(self):
        if not self._started:
            return
        self._view_hooks.unhook()
        self._ui_hooks.unhook()
        self._started = False
        self.close()

    def update(self, ea: int, create: bool):
        try:
            if not self._live_enabled:
                return

            if self.viewer is None:
                if create:
                    self.show(ea)
                return

            self.viewer.update(ea)
        except Exception as exc:
            print(f"[{NAME}] live update failed: {exc}")
            if DEBUG:
                traceback.print_exc()

    def _viewer_closed(self, viewer):
        if self.viewer is viewer:
            self.viewer = None
        self._live_enabled = False
        print(f"[{NAME}] live P-Code disabled; use {WANTED_KEY} to enable it")

    def close(self):
        """Close the viewer and suspend live updates until explicitly enabled."""
        self._live_enabled = False
        viewer = self.viewer
        self.viewer = None
        if viewer is not None:
            viewer._on_close = None
            viewer.Close()

    def toggle(self, ea: Optional[int] = None):
        """Toggle the live viewer from the plugin menu or hotkey."""
        if self.viewer is not None:
            self.close()
            return None
        return self.show(ea)

    def show(self, ea: Optional[int] = None):
        self._live_enabled = True
        if ea is None:
            ea = ida_kernwin.get_screen_ea()

        if self.viewer is not None:
            self.viewer.Show()
            self.viewer.update(ea)
            return self.viewer

        viewer = pcodecv_t(ea, self._viewer_closed)
        try:
            if not viewer.Create(use_colors=True):
                print(f"[{NAME}] no P-Code available at {ea:#x}")
                return None

            if not viewer.Show():
                print(f"[{NAME}] failed to show view")
                return None
        except Exception as exc:
            print(f"[{NAME}] failed to create live view: {exc}")
            if DEBUG:
                traceback.print_exc()
            try:
                viewer.Close()
            except Exception:
                pass
            return None

        self.viewer = viewer
        return viewer


# -----------------------------------------------------------------------
# Show P-Code View
_controller: Optional[PcodeController] = None


def get_controller() -> PcodeController:
    global _controller
    if _controller is None:
        _controller = PcodeController()
    return _controller


def show_pcodecv(ea: Optional[int] = None):
    controller = get_controller()
    controller.start()
    return controller.show(ea)


def close_pcodecv():
    """Close the live P-Code view and suspend automatic updates."""
    get_controller().close()


# -----------------------------------------------------------------------
class IDAPcode(idaapi.plugin_t):
    """IDA P-Code plugin class"""

    # Load only when invoked from the plugin menu or hotkey. PLUGIN_FIX would
    # initialize the live hooks every time IDA starts.
    flags = idaapi.PLUGIN_MOD | idaapi.PLUGIN_PROC
    comment = COMMENT_MESSAGE
    help = HELP_MESSAGE
    wanted_name = NAME
    wanted_hotkey = WANTED_KEY

    def __init__(self):
        self._controller = get_controller()

    def init(self):
        print(f"\n{NAME} ({__version__})")
        print(
            f"{NAME}: click an instruction in an IDA View to generate P-Code "
            f"in real time"
        )
        print(f"{NAME} shortcut key is {WANTED_KEY}\n")
        self._controller.start()
        return idaapi.PLUGIN_KEEP

    def run(self, arg):
        try:
            self._controller.toggle()
        except Exception as exc:
            print(f"[{NAME}] failed to show P-Code: {exc}")
            if DEBUG:
                traceback.print_exc()

    def term(self):
        self._controller.stop()
        if DEBUG:
            print(f"[{NAME}] terminated")


# -----------------------------------------------------------------------
def PLUGIN_ENTRY():
    try:
        return IDAPcode()
    except Exception as e:
        print(f"[{NAME}] {str(e)}\n{traceback.format_exc()}")


if __name__ == "__main__":
    try:
        show_pcodecv()
    except Exception as e:
        print(f"[{NAME}] {str(e)}\n{traceback.format_exc()}")

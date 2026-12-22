local M = {}
local home = vim.uv.os_homedir()
local executable = require("core.global").is_windows and "Scripts/python.exe" or "bin/python"

local function interpreter(dir)
	if dir and dir ~= "" then
		local path = vim.fs.joinpath(dir, executable)
		if vim.fn.executable(path) == 1 then
			return path
		end
	end
end

function M.resolve(root)
	local dir = root
	while dir and dir ~= home and dir ~= vim.fs.dirname(dir) do
		local python = interpreter(vim.fs.joinpath(dir, ".venv")) or interpreter(vim.fs.joinpath(dir, "venv"))
		if python then
			return python
		end
		dir = vim.fs.dirname(dir)
	end
	return interpreter(vim.env.VIRTUAL_ENV) or interpreter(vim.env.CONDA_PREFIX)
end

return M

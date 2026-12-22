local python = require("user.python")

return {
	before_init = function(_, config)
		local root = config.root_dir
		local settings = config.settings
		local path = python.resolve(root)
		if path then
			settings.python = settings.python or {}
			settings.python.pythonPath = settings.python.pythonPath or path
		end
	end,
}

set nocompatible
filetype plugin indent on
syntax enable
set number cursorline autoindent
set incsearch hlsearch ignorecase smartcase
set wildmenu showcmd
if has('mouse')
    set mouse=a
endif
if has('unnamedplus')
    set clipboard=unnamedplus
endif
if has('persistent_undo')
    let s:cache = empty($XDG_CACHE_HOME) ? expand('~/.cache') : $XDG_CACHE_HOME
    let s:undo = s:cache . '/vim/undo'
    if isdirectory(s:undo) || mkdir(s:undo, 'p', 0700)
        let &undodir = escape(s:undo, ' ,')
        set undofile
    endif
endif
nnoremap <silent> <leader><Space> :nohlsearch<CR>

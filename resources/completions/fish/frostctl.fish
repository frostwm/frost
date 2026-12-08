complete -c frostctl -f
complete -c frostctl -s j -l json -d 'Output JSON'
complete -c frostctl -s h -l help -d 'Show help message and exit'
complete -c frostctl -n 'not __fish_seen_subcommand_from outputs workspaces windows layers pick-window version' -a outputs -d 'List outputs'
complete -c frostctl -n 'not __fish_seen_subcommand_from outputs workspaces windows layers pick-window version' -a workspaces -d 'List workspaces'
complete -c frostctl -n 'not __fish_seen_subcommand_from outputs workspaces windows layers pick-window version' -a windows -d 'List windows'
complete -c frostctl -n 'not __fish_seen_subcommand_from outputs workspaces windows layers pick-window version' -a layers -d 'List layers'
complete -c frostctl -n 'not __fish_seen_subcommand_from outputs workspaces windows layers pick-window version' -a pick-window -d 'Pick a window interactively'
complete -c frostctl -n 'not __fish_seen_subcommand_from outputs workspaces windows layers pick-window version' -a version -d 'Show compositor version'

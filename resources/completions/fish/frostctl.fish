complete -c frostctl -f
complete -c frostctl -s j -l json -d 'Output JSON'
complete -c frostctl -s h -l help -d 'Show help message and exit'
complete -c frostctl -n 'not __fish_seen_subcommand_from outputs workspaces version' -a outputs -d 'List outputs'
complete -c frostctl -n 'not __fish_seen_subcommand_from outputs workspaces version' -a workspaces -d 'List workspaces'
complete -c frostctl -n 'not __fish_seen_subcommand_from outputs workspaces version' -a version -d 'Show compositor version'

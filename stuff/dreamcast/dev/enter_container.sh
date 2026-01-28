#!/bin/bash

# Get the directory where this script is located
SCRIPT_DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" &> /dev/null && pwd )"

# Load configuration
# Determine project root and source config
PROJECT_ROOT="$( cd "$SCRIPT_DIR/../../.." &> /dev/null && pwd )"
if [ -f "$PROJECT_ROOT/config.sh" ]; then
    source "$PROJECT_ROOT/config.sh"
else
    echo "Error: config.sh not found in $PROJECT_ROOT"
    exit 1
fi

if [ -z "$1" ]; then
    echo "==> [Host] Entering Podman container..."
    podman exec -it $CONTAINER_NAME bash -c "cd $PROJECT_DIR && $SOURCE_ENV && exec bash"
else
    # Execute command passed as argument
    # Join all arguments into a single string to be passed to bash -c
    CMD_STR="$*"
    podman exec -it $CONTAINER_NAME bash -c "cd $PROJECT_DIR && $SOURCE_ENV && $CMD_STR"
fi

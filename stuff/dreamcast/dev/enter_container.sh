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

# Check if podman is available
if ! command -v podman &> /dev/null; then
    echo "Error: 'podman' not found on host. Please install it to use the containerized build system."
    exit 1
fi

# Check if the container exists and is running
CONTAINER_STATUS=$(podman inspect -f '{{.State.Running}}' $CONTAINER_NAME 2>/dev/null || echo "not_found")

if [ "$CONTAINER_STATUS" == "not_found" ]; then
    echo "Error: Container '$CONTAINER_NAME' not found. Did you run the setup script?"
    exit 1
elif [ "$CONTAINER_STATUS" != "true" ]; then
    echo "==> [Host] Container '$CONTAINER_NAME' is not running. Attempting to start it..."
    podman start $CONTAINER_NAME || { echo "Error: Failed to start container '$CONTAINER_NAME'."; exit 1; }
fi

if [ -z "$1" ]; then
    echo "==> [Host] Entering Podman container ($CONTAINER_NAME)..."
    podman exec -it $CONTAINER_NAME bash -c "cd $PROJECT_DIR && $SOURCE_ENV && exec bash"
else
    # Execute command passed as argument
    # Join all arguments into a single string to be passed to bash -c
    CMD_STR="$@"
    podman exec -it $CONTAINER_NAME bash -c "cd $PROJECT_DIR && $SOURCE_ENV && $CMD_STR"
fi


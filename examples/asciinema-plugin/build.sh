#!/bin/bash
#
# Build script for guacamole-server plugins
# 
# This script compiles plugins as standalone .so files that can be
# mounted into the guacd container at runtime.
#
# Usage: ./build.sh [plugin-name]
#        ./build.sh                  # builds all plugins using Docker
#        ./build.sh asciinema        # builds only asciinema plugin
#        ./build.sh --native         # builds locally (may have glibc/musl issues)
#

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUTPUT_DIR="${SCRIPT_DIR}/build"

# Create output directory
mkdir -p "${OUTPUT_DIR}"

build_with_docker() {
    echo "Building plugins with Docker (Alpine/musl compatible)..."
    
    # Build the plugin builder image
    docker build -t guac-plugin-builder -f "${SCRIPT_DIR}/Dockerfile.plugin" "${SCRIPT_DIR}"
    
    # Extract built plugins
    docker run --rm -v "${OUTPUT_DIR}:/out" guac-plugin-builder
    
    echo ""
    echo "Built plugins:"
    ls -la "${OUTPUT_DIR}"/*.so 2>/dev/null || echo "No plugins found"
}

build_native() {
    local name=$1
    local source="${SCRIPT_DIR}/${name}-plugin.c"
    local output="${OUTPUT_DIR}/${name}-plugin.so"
    
    if [ ! -f "$source" ]; then
        echo "Error: Source file not found: $source"
        return 1
    fi
    
    echo "Building ${name}-plugin.so (native)..."
    gcc -shared -fPIC -O2 -Wall -o "$output" "$source" -lpthread
    echo "  -> ${output}"
    echo ""
    echo "WARNING: Native build may not work in Alpine containers due to glibc/musl differences."
    echo "Use './build.sh' (without --native) for Docker-compatible builds."
}

# Handle arguments
case "$1" in
    --native)
        if [ -n "$2" ]; then
            build_native "$2"
        else
            for source in "${SCRIPT_DIR}"/*-plugin.c; do
                if [ -f "$source" ]; then
                    name=$(basename "$source" | sed 's/-plugin\.c$//')
                    build_native "$name"
                fi
            done
        fi
        ;;
    "")
        build_with_docker
        ;;
    *)
        # Build specific plugin with docker
        echo "Building single plugin with Docker..."
        docker build -t guac-plugin-builder -f "${SCRIPT_DIR}/Dockerfile.plugin" "${SCRIPT_DIR}"
        docker run --rm -v "${OUTPUT_DIR}:/out" guac-plugin-builder sh -c "cp /output/$1-plugin.so /out/ 2>/dev/null || echo 'Plugin not found: $1'"
        ;;
esac

echo ""
echo "Done! To use a plugin with guacd:"
echo "  docker run -v ${OUTPUT_DIR}/<plugin>.so:/tmp/guacd-plugin:ro guacamole-server"

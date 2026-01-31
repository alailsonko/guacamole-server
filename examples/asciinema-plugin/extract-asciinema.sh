#!/bin/bash
#
# Extract asciinema and Python dependencies from Alpine container
# These files can be mounted into the guacd container to enable
# asciinema-based session recording.
#
# Usage:
#   ./extract-asciinema.sh [output_dir]
#
# Output:
#   output_dir/
#     asciinema                - asciinema script
#     python3                  - Python binary (renamed from python3.11)
#     libpython3.11.so.1.0     - Python shared library
#     lib/python3.11/          - Python standard library
#

set -e

OUTPUT_DIR="${1:-./asciinema-bundle}"

echo "Extracting asciinema bundle to: $OUTPUT_DIR"

# Clean and create output directory
rm -rf "$OUTPUT_DIR"
mkdir -p "$OUTPUT_DIR/lib"

# Create a temporary container with asciinema installed
CONTAINER_ID=$(docker create alpine:3.18 sh -c 'apk add --no-cache asciinema')

# Start and wait for package installation
docker start -a "$CONTAINER_ID" || true

# Extract needed files
echo "Extracting asciinema script..."
docker cp "$CONTAINER_ID:/usr/bin/asciinema" "$OUTPUT_DIR/"

echo "Extracting Python binary..."
docker cp "$CONTAINER_ID:/usr/bin/python3.11" "$OUTPUT_DIR/python3"

echo "Extracting Python shared library..."
docker cp "$CONTAINER_ID:/usr/lib/libpython3.11.so.1.0" "$OUTPUT_DIR/"

echo "Extracting Python standard library..."
docker cp "$CONTAINER_ID:/usr/lib/python3.11" "$OUTPUT_DIR/lib/"

# Cleanup
docker rm -f "$CONTAINER_ID" > /dev/null

echo ""
echo "Done! Bundle extracted to: $OUTPUT_DIR"
echo ""
echo "Contents:"
ls -la "$OUTPUT_DIR/"
echo ""
echo "To use with guacd, mount these volumes:"
echo ""
echo "docker run -d \\"
echo "  -v \$(pwd)/build/asciinema-plugin.so:/tmp/guacd-plugin:ro \\"
echo "  -v \$(pwd)/$OUTPUT_DIR/asciinema:/usr/bin/asciinema:ro \\"
echo "  -v \$(pwd)/$OUTPUT_DIR/python3:/usr/bin/python3:ro \\"
echo "  -v \$(pwd)/$OUTPUT_DIR/libpython3.11.so.1.0:/usr/lib/libpython3.11.so.1.0:ro \\"
echo "  -v \$(pwd)/$OUTPUT_DIR/lib/python3.11:/usr/lib/python3.11:ro \\"
echo "  -v /path/to/recordings:/recordings \\"
echo "  guacd"

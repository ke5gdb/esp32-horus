#!/bin/bash
# Starts WebHorus and opens it in Chrome, or in Edge.
cd "$(dirname "$0")" || exit 1
if ! python3 -c 'import sys; sys.exit(sys.version_info < (3, 7))' 2>/dev/null; then
    echo "Python 3 is missing. Run:  xcode-select --install   (needs internet), then start this again."
    exit 1
fi
(
    sleep 1
    open -a "Google Chrome" http://localhost:8073 2>/dev/null ||
        open -a "Microsoft Edge" http://localhost:8073 2>/dev/null ||
        echo "Open http://localhost:8073 in Chrome or Edge. Safari and Firefox cannot use the receiver."
) &
exec python3 serve.py

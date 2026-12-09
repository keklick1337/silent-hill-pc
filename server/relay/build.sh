#!/usr/bin/env bash
# Build the relay (server/relay/go, docs/coop/relay.md) as static Linux binaries into server/relay/dist/:
# shpc-relay-linux-x86_64 and shpc-relay-linux-arm64. The Go toolchain is fetched into third_party/deps/go/ (beside
# the other fetched dependencies, not in git) and its SHA-256 checked; the modules are those pinned by go.mod and
# go.sum, downloaded into the same directory.
# Nothing is installed into the system. The same sources and toolchain give the same bytes (-trimpath, no build id,
# no VCS stamp).
#
# Each binary is also packed with its licenses, the example config, the systemd unit and the README into
# shpc-relay-linux-<arch>.tar.gz, the archive a relay's owner downloads. The master a binary registers with when it
# is given none is SH_RELAY_DEFAULT_MASTER (default: the project's; a relay's owner names another by an argument,
# --master, SH_RELAY_MASTER or relay.conf).
#
# Usage: server/relay/build.sh [x86_64|arm64 ...]   (default: both)
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
GO_VERSION="1.27.5"
declare -A GO_SHA256=(
    [amd64]="174b28eaedab04ef98bf14ee72d24122d14f66fcde618c76028b61d9f88fff91"
    [arm64]="6646f0fca41f88090aef3ebbfc2b93a80b33c329f16f8a140302809eea0ebbdb"
)
TOOLS="${SH_GO_DEPS:-$HERE/../../third_party/deps/go}"
DIST="$HERE/dist"
DEFAULT_MASTER="${SH_RELAY_DEFAULT_MASTER-https://shpcmasterserver.trustcrypt.com}"
if [[ "$DEFAULT_MASTER" =~ [[:space:]\'\"] ]]; then
    echo "build: SH_RELAY_DEFAULT_MASTER must not contain spaces or quotes" >&2
    exit 2
fi

case "$(uname -m)" in
    x86_64 | amd64) host=amd64 ;;
    aarch64 | arm64) host=arm64 ;;
    *) echo "build: no Go toolchain pinned for $(uname -m)" >&2; exit 1 ;;
esac
GOROOT_DIR="$TOOLS/go$GO_VERSION.linux-$host"
if [[ ! -x "$GOROOT_DIR/bin/go" ]]; then
    archive="go$GO_VERSION.linux-$host.tar.gz"
    mkdir -p "$TOOLS/download"
    echo "build: fetching $archive"
    curl -fsSL --retry 3 -o "$TOOLS/download/$archive" "https://go.dev/dl/$archive"
    echo "${GO_SHA256[$host]}  $TOOLS/download/$archive" | sha256sum -c --quiet -
    rm -rf "$GOROOT_DIR.tmp" && mkdir -p "$GOROOT_DIR.tmp"
    tar -xzf "$TOOLS/download/$archive" -C "$GOROOT_DIR.tmp" --strip-components=1
    mv "$GOROOT_DIR.tmp" "$GOROOT_DIR"
    rm -f "$TOOLS/download/$archive"
fi

# Only the fetched toolchain, never the system's or one it would download itself; the user's Go settings are ignored.
export GOROOT="$GOROOT_DIR" PATH="$GOROOT_DIR/bin:$PATH"
export GOTOOLCHAIN=local GOENV=off GOFLAGS=-mod=readonly GOWORK=off
export GOPATH="$TOOLS/path" GOMODCACHE="$TOOLS/path/pkg/mod" GOCACHE="$TOOLS/cache"
export CGO_ENABLED=0

cd "$HERE/go"
go mod download
go mod verify >/dev/null
go vet ./...
go test ./...

targets=("$@")
[[ ${#targets[@]} -gt 0 ]] || targets=(x86_64 arm64)
mkdir -p "$DIST"
for t in "${targets[@]}"; do
    case "$t" in
        x86_64) arch=amd64 ;;
        arm64) arch=arm64 ;;
        *) echo "build: unknown target $t (x86_64 or arm64)" >&2; exit 2 ;;
    esac
    GOOS=linux GOARCH=$arch go build -trimpath -buildvcs=false -ldflags "-s -w -buildid= -X main.defaultMaster=$DEFAULT_MASTER" \
        -o "$DIST/shpc-relay-linux-$t" .
    echo "build: $DIST/shpc-relay-linux-$t ($(stat -c %s "$DIST/shpc-relay-linux-$t") bytes)"
done

# The license texts of what is linked in (COPYRIGHT.md, section 2), to ship beside the binary.
rm -rf "$DIST/licenses" && mkdir -p "$DIST/licenses"
cp "$GOROOT/LICENSE" "$DIST/licenses/LICENSE-go.txt"
cp "$HERE/../../LICENSE" "$DIST/licenses/LICENSE-shpc-relay.txt"
go version -m "$DIST/shpc-relay-linux-${targets[0]}" | awk '$1 == "dep" { print $2 }' | while read -r mod; do
    cp "$(go list -m -f '{{.Dir}}' "$mod")/LICENSE" "$DIST/licenses/LICENSE-$(echo "$mod" | tr '/' '_').txt"
done

# One archive per binary, the same bytes from the same inputs (sorted names, fixed times and owners, gzip -n).
for t in "${targets[@]}"; do
    pkg="shpc-relay-linux-$t"
    stage="$DIST/stage/$pkg"
    rm -rf "$DIST/stage" && mkdir -p "$stage"
    cp "$DIST/$pkg" "$stage/shpc-relay"
    cp "$HERE/relay.conf.example" "$HERE/README.md" "$stage/"
    cp "$HERE/../deploy/systemd/shpc-relay.service" "$stage/"
    cp -r "$DIST/licenses" "$stage/licenses"
    tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner -C "$DIST/stage" -cf - "$pkg" |
        gzip -9n >"$DIST/$pkg.tar.gz"
    rm -rf "$DIST/stage"
    echo "build: $DIST/$pkg.tar.gz"
done
(cd "$DIST" && sha256sum shpc-relay-linux-* >SHA256SUMS)

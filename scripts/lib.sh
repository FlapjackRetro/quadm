#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Shared helpers for QuadM scripts: logging and deps.lock (pinned dependencies, decision #8).
# Expects ROOT, DEPS and RECORD to be set by the caller.

die() { echo "error: $*" >&2; exit 1; }
log() { echo "==> $*"; }

# --- deps.lock helpers -------------------------------------------------------
lock_field() {  # name column(1-based)
  awk -F'\t' -v n="$1" -v c="$2" '$0 !~ /^#/ && $1 == n { print $c; exit }' "$LOCK"
}

lock_set_pin() {  # name pin
  local tmp
  tmp="$(mktemp)"
  awk -F'\t' -v OFS='\t' -v n="$1" -v p="$2" '$0 !~ /^#/ && $1 == n { $6 = p } { print }' "$LOCK" >"$tmp"
  mv "$tmp" "$LOCK"
}

check_pin() {  # name actual
  local name="$1" actual="$2" pinned
  pinned="$(lock_field "$name" 6)"
  if [[ "$pinned" == "-" ]]; then
    if [[ $RECORD -eq 1 ]]; then
      lock_set_pin "$name" "$actual"
      log "$name: recorded pin $actual"
    else
      die "$name has no pin in deps.lock (got $actual). Re-run with --record, review, and commit deps.lock."
    fi
  elif [[ "$pinned" != "$actual" ]]; then
    die "$name does not match deps.lock: expected $pinned, got $actual"
  else
    log "$name: pin verified"
  fi
}

fetch_git() {  # name
  local name="$1" url ref dir commit
  url="$(lock_field "$name" 4)"
  ref="$(lock_field "$name" 5)"
  dir="$DEPS/src/$name"
  [[ -n "$url" ]] || die "$name missing from deps.lock"
  if [[ ! -d "$dir/.git" ]]; then
    log "cloning $name @ $ref"
    git clone --quiet --depth 1 --branch "$ref" "$url" "$dir"
  else
    log "$name already present"
  fi
  commit="$(git -C "$dir" rev-parse HEAD)"
  check_pin "$name" "$commit"
}

fetch_file() {  # name dest
  local name="$1" dest="$2" url sum
  url="$(lock_field "$name" 4)"
  [[ -n "$url" ]] || die "$name missing from deps.lock"
  if [[ ! -f "$dest" ]]; then
    log "downloading $name"
    curl -fL --retry 3 -o "$dest.part" "$url"
    mv "$dest.part" "$dest"
  fi
  sum="$(sha256sum "$dest" | cut -d' ' -f1)"
  check_pin "$name" "$sum"
}


# Fetches only `paths` of a git dependency at its pinned commit (partial clone: other files' contents
# are never downloaded). Used for repos where most of the content isn't needed.
fetch_git_sparse() {  # name path...
  local name="$1" url ref pin dir target commit
  shift
  url="$(lock_field "$name" 4)"
  ref="$(lock_field "$name" 5)"
  pin="$(lock_field "$name" 6)"
  dir="$DEPS/src/$name"
  [[ -n "$url" ]] || die "$name missing from deps.lock"
  if [[ ! -d "$dir/.git" ]]; then
    git init --quiet "$dir"
    git -C "$dir" remote add origin "$url"
    git -C "$dir" config remote.origin.promisor true
    git -C "$dir" config remote.origin.partialclonefilter blob:none
  fi
  git -C "$dir" sparse-checkout set --no-cone "$@"
  target="$ref"
  [[ "$pin" != "-" ]] && target="$pin"
  log "fetching $name @ $target (${*})"
  git -C "$dir" fetch --quiet --depth 1 --filter=blob:none origin "$target"
  git -C "$dir" checkout --quiet --force FETCH_HEAD
  commit="$(git -C "$dir" rev-parse HEAD)"
  check_pin "$name" "$commit"
}

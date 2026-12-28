#!/usr/bin/env bash

# A mirror can briefly serve a package index from a different publication.
update_index() {
  sudo apt-get -o Acquire::http::No-Cache=true update
}
update_index || { sleep 30; update_index; } || { sleep 90; update_index; }

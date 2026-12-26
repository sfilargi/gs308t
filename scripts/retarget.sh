#!/bin/bash
# Inside the container: empty the target filesystem so dropped packages disappear, keeping everything compiled.
set -eu
rm -rf out/ram/target; find out/ram/build -name .stamp_target_installed -delete
rm -f out/ram/build/host-gcc-final-*/.stamp_host_installed out/ram/build/linux-*/.stamp_images_installed

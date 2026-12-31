export PATH := $(shell echo "$$PATH" | tr ':' '\n' | grep -v '^/mnt/[a-z]/' | paste -sd: -)

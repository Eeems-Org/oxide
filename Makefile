.PHONY: all
all: release

.ONESHELL:

MAKEFLAGS := --jobs=$(shell nproc)

DIST=$(CURDIR)/release
BUILD=$(CURDIR)/.build
BUILDNAME?=oxide
TOOLCHAIN?=5.8.203
PODMAN?=podman

ifneq ($(filter debug,$(FEATURES)),)
CONFIG += CONFIG+="debug"
else
CONFIG += CONFIG+="release"
endif
ifneq ($(filter sentry,$(FEATURES)),)
CONFIG += DEFINES+=SENTRY
endif

OBJ = oxide.pro
OBJ = LICENSE.md
OBJ += $(wildcard applications/**)
OBJ += $(wildcard assets/**)
OBJ += $(wildcard interfaces/**)
OBJ += $(wildcard qmake/**)
OBJ += $(wildcard shared/**)
OBJ += $(wildcard tests/**)

.PHONY: clean-base
clean-base:
	rm -rf \
		$(DIST) \
		$(BUILD)/$(BUILDNAME)/Makefile \
		$(BUILD)/$(BUILDNAME)/shared/cpptrace/src \
		$(BUILD)/$(BUILDNAME)/shared/sentry/src \
		$(BUILD)/$(BUILDNAME)/shared/libghostty-vt/src
.PHONY: clean
clean: clean-base
	rm -rf $(BUILD)

.NOTPARALLEL: release
.PHONY: release
release: clean-base qmake install

.NOTPARALLEL: qmake
.PHONY: qmake
qmake: build
	# Force sentry makefile to regenerate so that install targets get added when being build in vbuild
	cd $(BUILD)/$(BUILDNAME)/shared/sentry && make qmake
	# Force cpptrace/sentry makefile to regenerate so that install targets get added when being built in vbuild
	cd $(BUILD)/$(BUILDNAME)/shared/cpptrace && make qmake
	# Force liboxide makefile to regenerate so that install targets get added when being built in vbuild
	cd $(BUILD)/$(BUILDNAME)/shared/liboxide && make qmake
	# Force libblight makefile to regenerate so that install targets get added when being built in vbuild
	cd $(BUILD)/$(BUILDNAME)/shared/libblight && make qmake
	# Force libblight_protocol makefile to regenerate so that install targets get added when being built in vbuild
	cd $(BUILD)/$(BUILDNAME)/shared/libblight_protocol && make qmake
	# Force libghostty-vt makefile to regenerate so that install targets get added when being built in vbuild
	cd $(BUILD)/$(BUILDNAME)/shared/libghostty-vt && make qmake

.NOTPARALLEL: install
.PHONY: install
install: build $(DIST)
	INSTALL_ROOT=$(DIST) $(MAKE) --output-sync=target -C $(BUILD)/$(BUILDNAME) install

.PHONY: build
build: $(BUILD)/$(BUILDNAME)/Makefile
	$(MAKE) --output-sync=target -C $(BUILD)/$(BUILDNAME) all

.PHONY: package
package: package-armv7 package-aarch64

.PHONY: build-armv7
build-armv7: build-rm1

.PHONY: build-aarch64
build-aarch64: build-rmpp

.PHONY: package-armv7
package-armv7: $(DIST)/armv7/APKINDEX.tar.gz

.PHONY: package-aarch64
package-aarch64: $(DIST)/aarch64/APKINDEX.tar.gz

$(DIST)/%/APKINDEX.tar.gz: $(DIST) $(BUILD)/package/oxide.tar.gz $(BUILD)/package/VELBUILD
	set -e
	rm -f \
		$(DIST)/$*/*.apk \
		$(BUILD)/package/dist/$*/*.apk
	CARCH=$* vbuild -C $(BUILD)/package
	@echo "Creating APKINDEX.tar.gz"
	$(PODMAN) run \
		--rm \
		--interactive \
		--volume="$(BUILD)/package/dist/$*:/packages" \
		--volume="$$HOME/.config/vbuild:/keys:ro" \
		--workdir=/packages \
		--env=key=$${VBUILD_KEY_NAME:-vbuild} \
		ghcr.io/eeems/vbuild-builder:main \
		sh -e <<-'EOT'
			cp /keys/$$key.rsa* /etc/apk/keys/
			apk index --no-warnings --output=APKINDEX.tar.gz *.apk
			tar xOf APKINDEX.tar.gz APKINDEX
			abuild-sign -k /keys/$$key.rsa APKINDEX.tar.gz
			cp /keys/$$key.rsa.pub .
		EOT
	mkdir -p $(DIST)/$*
	cp -af $(BUILD)/package/dist/$*/. $(DIST)/$*
	[ -f $(DIST)/$*/APKINDEX.tar.gz ]

.PHONY: deploy-armv7
deploy-armv7: _deploy-armv7

.PHONY: deploy-aarch64
deploy-aarch64: _deploy-aarch64

_deploy-%: package-%
	rsync -aP --delete $(DIST)/$* remarkable:/home/root/packages

.NOTPARALLEL: install-armv7
.PHONY: install-armv7
install-armv7: deploy-armv7 _install-armv7

.NOTPARALLEL: install-aarch64
.PHONY: install-aarch64
install-aarch64: deploy-aarch64 _install-aarch64

.PHONY: _install
_install-%:
	ssh remarkable bash -le <<-'EOT'
		repo='@oxide /home/root/packages'
		if ! grep -qF "$$repo" /home/root/.vellum/etc/apk/repositories 2>/dev/null; then
			echo "$$repo" >> /home/root/.vellum/etc/apk/repositories
		fi
		key="$${VBUILD_KEY_NAME:-vbuild}.rsa.pub"
		if [ ! -f "/home/root/.vellum/etc/apk/keys/$$key" ];then
			cp "/home/root/packages/$*/$$key" "/home/root/.vellum/etc/apk/keys/$$key"
		fi
		vellum --interactive=no update
		vellum --interactive=no add lockscreen_hook@oxide launcherctl-oxide@oxide oxide-tests@oxide oxide-extra@oxide oxide-xovi@oxide || vellum --interactive=no fix
		vellum --interactive=no add lockscreen_hook@oxide launcherctl-oxide@oxide oxide-tests@oxide oxide-extra@oxide oxide-xovi@oxide
		vellum --interactive=no upgrade || vellum --interactive=no fix
		launcherctl stop-launcher
		find /home/root/.local/share/tests/ -type f -executable | while read -r test;do $$test;done
		if [[ "$$(launcherctl current-launcher)" == "oxide" ]];then
			echo "Restarting oxide"
			launcherctl restart-launcher
		else
			echo "Switching to oxide"
			launcherctl switch-launcher --start oxide
		fi
	EOT

.PHONY: build-rm1
build-rm1: _build-rm1

.PHONY: build-rm2
build-rm2: _build-rm2

.PHONY: build-rmpp
build-rmpp: _build-rmpp

.PHONY: build-rmppm
build-rmppm: _build-rmppm

.PHONY: build-rmppure
build-rmppure: _build-rmppure

.PHONY: build-amd64
build-amd64: BUILDNAME=oxide-amd64
build-amd64: build

.PHONY: run-amd64
run-amd64: BUILDNAME=oxide-amd64
run-amd64: build-amd64
	cd $(BUILD)/$(BUILDNAME)
	export LD_LIBRARY_PATH="shared/liboxide:shared/libblight:shared/libblight_protocol:shared/libghostty-vt/lib:shared/cpptrace/lib"
	export QT_QPA_PLATFORM_PLUGIN_PATH="shared/qpa"
	applications/display-server/blight --break-lock &
	export DBUS_SYSTEM_BUS_ADDRESS="$$DBUS_SESSION_BUS_ADDRESS"
	applications/system-service/tarnish --break-lock &
	wait

.PHONY: _build-%
_build-%: $(DIST)
	podman run \
		--env BUILDNAME=oxide-$* \
		--rm \
		--volume=$(CURDIR):/src \
		--workdir=/src \
		ghcr.io/eeems-org/oxide-toolchain:$(TOOLCHAIN)-$* \
		bash -exc 'source $$ENVIRONMENT_SETUP; make FEATURES=$(FEATURES) install'

$(DIST):
	mkdir -p $(DIST)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/.nobackup: $(BUILD)
	touch $(BUILD)/.nobackup

$(BUILD)/$(BUILDNAME): $(BUILD)/.nobackup
	mkdir -p $(BUILD)/$(BUILDNAME)

ifneq ($(strip $(shell cat $(BUILD)/$(BUILDNAME)/.config 2>/dev/null)),$(strip $(CONFIG)))
.PHONY: $(BUILD)/$(BUILDNAME)/.config
$(BUILD)/$(BUILDNAME)/.config: $(BUILD)/$(BUILDNAME)
	printf '%s\n' '$(CONFIG)' > $(BUILD)/$(BUILDNAME)/.config
	rm -f $(BUILD)/$(BUILDNAME)/*/*/*.gch/c++

$(BUILD)/$(BUILDNAME)/Makefile: $(BUILD)/$(BUILDNAME) $(BUILD)/$(BUILDNAME)/.config
endif
$(BUILD)/$(BUILDNAME)/Makefile:
	cd $(BUILD)/$(BUILDNAME) && qmake -r $(CONFIG) $(CURDIR)

$(BUILD)/package:
	mkdir -p $(BUILD)/package
	rm -rf $(BUILD)/package/build

$(BUILD)/package/oxide.tar.gz: $(OBJ) $(BUILD)/package
	rm -f $(BUILD)/package/oxide.tar.gz
	tar \
		--exclude='$(CURDIR)/.git' \
		--exclude='$(CURDIR)/dist' \
		--exclude='shared/libghostty-vt/src/.zig-cache' \
		--exclude='shared/libghostty-vt/src/zig-pkg' \
		--exclude='$(BUILD)' \
		--exclude='$(DIST)' \
		-czvf $(BUILD)/package/oxide.tar.gz \
		applications \
		assets \
		interfaces \
		qmake \
		shared \
		tests \
		oxide.pro \
		Makefile \
		LICENSE.md

$(BUILD)/package/VELBUILD: $(BUILD)/package $(OBJ) VELBUILD
	VERSION="$${VERSION:-$$(grep 'VERSION =' qmake/common.pri | awk '{print $$3}')}"
	version="$$(echo "$$VERSION" | sed 's/_.*//')"
	CODE_VERSION="$$(grep '^VERSION =' qmake/common.pri | awk '{print $$3}')"
	if [ -n "$$CODE_VERSION" ] && [ "$$(printf '%s\n%s' "$$version" "$$CODE_VERSION" | sort -V -u | wc -l)" -ne 1 ]; then
		echo "Error: VERSION '$$version' does not match VERSION '$$CODE_VERSION' in qmake/common.pri"
		exit 1
	fi
	version="$$(echo "$$version" | cut -d. -f1-2)"
	OXIDE_VERSION="$$(grep '#define OXIDE_VERSION' shared/liboxide/meta.h | rev | cut -d' ' -f1 | rev | tr -d '"')"
	if [ -n "$$OXIDE_VERSION" ] && [ "$$(printf '%s\n%s' "$$version" "$$OXIDE_VERSION" | sort -V -u | wc -l)" -ne 1 ]; then
		echo "Error: VERSION '$$version' does not match OXIDE_VERSION '$$OXIDE_VERSION' in shared/liboxide/meta.h"
		exit 1
	fi
	REV="$${REV-$$(TZ=UTC git show -s --date=format:'%Y%m%d' --format=%cd HEAD)}"
	if [ -n "$$REV" ]; then
		sed "s/~VERSION~/$${VERSION}_git$${REV}/" ./VELBUILD > $(BUILD)/package/VELBUILD
		if git diff --quiet HEAD 2>/dev/null; then
			TIMESTAMP=$$(git show -s --format=%ct HEAD)
		else
			TIMESTAMP=$$(date +%s)
		fi
		MIDNIGHT=$$(TZ=UTC date -d "$$REV" +%s)
		PKGREL=$$((TIMESTAMP - MIDNIGHT))
	else
		sed "s/~VERSION~/$${VERSION}/" ./VELBUILD > $(BUILD)/package/VELBUILD
		PKGREL=0
	fi
	sed -i "s/~TIMESTAMP~/$${PKGREL}/" $(BUILD)/package/VELBUILD
	vbuild -C $(BUILD)/package checksum

SRC_FILES = $(shell find -name '*.sh' | grep -v shared/sentry | grep -v shared/libghostty-vt | grep -v shared/cpptrace | grep -v shared/doxygen-awesome-css )
SRC_FILES += VELBUILD

CPP_FILES = $(wildcard applications/**/*.cpp) $(wildcard applications/**/*.h)
CPP_FILES += $(wildcard shared/**/*.cpp) $(wildcard shared/**/*.h)
CPP_FILES += $(wildcard tests/**/*.cpp) $(wildcard tests/**/*.h)

.PHONY: lint
lint:
	@shfmt \
		-d\
		-s \
		-i 4 \
		-bn \
		-sr \
		$(SRC_FILES)
	@clang-format \
		--dry-run \
		--Werror \
		--fallback-style=mozilla \
		$(CPP_FILES)

.PHONY: format
format:
	@shfmt \
		-l \
		-w \
		-s \
		-i 4 \
		-bn \
		-sr \
		$(SRC_FILES)
	@clang-format \
		--fallback-style=mozilla \
		-i \
		$(CPP_FILES)

.PHONY: toolchain
toolchain: toolchain-rm1 toolchain-rm2 toolchain-rmpp toolchain-rmppm toolchain-rmppure

.PHONY: toolchain-rm1
toolchain-rm1: DEVICE=rm1
toolchain-rm1: ZIG_TARGET=arm-linux-gnueabihf
toolchain-rm1: ENVIRONMENT_SETUP=/opt/codex/rm1/$(TOOLCHAIN)/environment-setup-cortexa9hf-neon-remarkable-linux-gnueabi
toolchain-rm1: _toolchain-rm1

.PHONY: toolchain-rm2
toolchain-rm2: DEVICE=rm2
toolchain-rm2: ZIG_TARGET=arm-linux-gnueabihf
toolchain-rm2: ENVIRONMENT_SETUP=/opt/codex/rm2/$(TOOLCHAIN)/environment-setup-cortexa7hf-neon-remarkable-linux-gnueabi
toolchain-rm2: _toolchain-rm2

.PHONY: toolchain-rmpp
toolchain-rmpp: DEVICE=rmpp
toolchain-rmpp: ZIG_TARGET=aarch64-linux-gnu
toolchain-rmpp: ENVIRONMENT_SETUP=/opt/codex/ferrari/$(TOOLCHAIN)/environment-setup-cortexa53-crypto-remarkable-linux
toolchain-rmpp: _toolchain-rmpp

.PHONY: toolchain-rmppm
toolchain-rmppm: DEVICE=rmppm
toolchain-rmppm: ZIG_TARGET=aarch64-linux-gnu
toolchain-rmppm: ENVIRONMENT_SETUP=/opt/codex/chiappa/$(TOOLCHAIN)/environment-setup-cortexa55-remarkable-linux
toolchain-rmppm: _toolchain-rmppm

.PHONY: toolchain-rmppure
toolchain-rmppure: DEVICE=rmppure
toolchain-rmppure: ZIG_TARGET=aarch64-linux-gnu
toolchain-rmppure: ENVIRONMENT_SETUP=/opt/codex/tatsu/$(TOOLCHAIN)/environment-setup-cortexa55-remarkable-linux
toolchain-rmppure: _toolchain-rmppure

.PHONY: _toolchain-%
_toolchain-%:
	$(PODMAN) build \
		-f toolchain/Containerfile \
		--build-arg VERSION=$(TOOLCHAIN) \
		--build-arg DEVICE=$* \
		--build-arg ENVIRONMENT_SETUP=$(ENVIRONMENT_SETUP) \
		--build-arg ZIG_TARGET=$(ZIG_TARGET) \
		--label "org.opencontainers.image.source=https://github.com/Eeems-Org/oxide" \
		$(if $(REVISION),--label "org.opencontainers.image.revision=$(REVISION)",) \
		-t ghcr.io/eeems-org/oxide-toolchain:$(TOOLCHAIN)-$* \
		.

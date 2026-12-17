#!/bin/bash -e
# shellcheck disable=SC2016
###############################################################
# SPDX-License-Identifier: BSD-2-Clause-Patent
# SPDX-FileCopyrightText: 2019-2020 the prplMesh contributors (see AUTHORS.md)
# This code is subject to the terms of the BSD+Patent license.
# See LICENSE file for more details.
###############################################################

scriptdir="$(cd "${0%/*}"; pwd)"
rootdir="${scriptdir%/*/*/*/*}"

# shellcheck source=functions.sh
. "${rootdir}/tools/functions.sh"

set -o pipefail

usage() {
    echo "usage: $(basename "$0") -d <target_device> [-c <cache_dir>] [-hiorstv]"
    echo "  options:"
    echo "      -h|--help - show this help menu"
    echo "      -v|--verbose - increase the script's verbosity"
    echo "      -c|--cache - directory to keep the prplOS git clone in, used to find"
    echo "                   the toolchain commit (default: <prplMesh>/build)"
    echo "      -d|--target-device the device to build for"
    echo "      --docker-target-stage docker target build stage (implies -i)"
    echo "      -i|--image - build the docker image only"
    echo "      -o|--prplos-version - the prplOS version (commit hash) to use"
    echo "      -r|--prplos-repository - the prplOS repository to use"
    echo "      -s|--shell-only - don't build prplMesh, drop into a shell instead"
    echo "      -t|--tag - the tag to use for the builder image"
    echo " -d is always required."
    echo ""
}

build_image() {
    build_dir="$1"
    mkdir -p "$build_dir"
    DOCKER_BUILDKIT=0 docker build --tag "$image_tag" \
           --build-arg PRPLOS_REPOSITORY="$PRPLOS_REPOSITORY" \
           --build-arg PRPLOS_VERSION="$PRPLOS_VERSION" \
           --build-arg TOOLCHAIN_VERSION="$TOOLCHAIN_VERSION" \
           --build-arg TARGET_SYSTEM="$TARGET_SYSTEM" \
           --target="$DOCKER_TARGET_STAGE" \
           "$scriptdir/" \
      | awk -v LOGFILE="$build_dir/openwrt-build.log" '
          BEGIN { p = 1; }
          /Finished building prplOS/ { p = 1; }
          p || /^make\[[0-3]\]|time:/ { print; }
          !p { print >> LOGFILE; }
          /Building prplOS/ { p = 0; }'
}

# Lab: fetch <url> <ref> into <dir> and record the revision in <dir>/.lab_rev.
# An empty <ref> removes the marker, so the prplOS feed version is used.
lab_fetch_src() {
    local name="$1" url="$2" ref="$3" dir="$4"
    if [ -z "$ref" ] ; then
        rm -f "$dir/.lab_rev"
        return 0
    fi
    dbg "Fetching $name $ref from $url"
    git init --quiet "$dir" || exit 1
    git -C "$dir" fetch --quiet --depth 1 "$url" "$ref" || exit 1
    git -C "$dir" checkout --quiet --force FETCH_HEAD || exit 1
    git -C "$dir" clean --quiet -ffdx || exit 1
    git -C "$dir" rev-parse HEAD > "$dir/.lab_rev" || exit 1
    dbg "$name revision: $(cat "$dir/.lab_rev")"
}

build_prplmesh() {
    build_dir="$1"
    container_name="prplmesh-builder-${TARGET_DEVICE}-$(uuidgen)"
    local command interactive
    if [ "$SHELL_ONLY" == true ] ; then
        command="bash"
        # to get an interactive shell, we have to use `-it`:
        interactive="-it"
    else
        command="./build_scripts/build.sh"
        # when doing non-interactive builds (e.g. in CI), `-t` can't
        # be used:
        interactive="-i"
    fi
    dbg "Container name will be $container_name"
    # Lab: fetch libswlc (LIBSWLC_GIT_REF), libswla (LIBSWLA_GIT_REF) and pWHM
    # (PWHM_GIT_REF) so scripts/build.sh rebuilds them instead of the prplOS
    # feed versions.
    # build/ is visible in the container through the read-only
    # prplMesh_source mount (and excluded from the prplMesh copy).
    lab_fetch_src libswlc "$LIBSWLC_GIT_URL" "$LIBSWLC_GIT_REF" "${rootdir}/build/libswlc-src"
    lab_fetch_src libswla "$LIBSWLA_GIT_URL" "$LIBSWLA_GIT_REF" "${rootdir}/build/libswla-src"
    lab_fetch_src pWHM "$PWHM_GIT_URL" "$PWHM_GIT_REF" "${rootdir}/build/pwhm-src"
    trap 'docker rm -f $container_name' EXIT
    docker run "$interactive" \
           --name "$container_name" \
           -e TARGET_SYSTEM \
           -e PRPLOS_VERSION \
           -e PRPLMESH_VERSION \
           -v "$scriptdir/scripts:/home/openwrt/openwrt/build_scripts/:ro" \
           -v "${rootdir}:/home/openwrt/prplMesh_source:ro" \
           "$image_tag" \
           "$command"
    mkdir -p "$build_dir"
    # Note: docker cp does not support globbing, so we need to copy the folder
    docker cp "${container_name}:/home/openwrt/openwrt/artifacts/" "$build_dir"
    mv "$build_dir/artifacts/"* "$build_dir"
    rm -r "$build_dir/artifacts/"
}

# Find the closest commit since PRPLOS_VERSION that changed the toolchain, the host
# tools, the default feeds (feeds.conf.default) or any of the TOOLCHAIN_PROFILES
# The clone is kept in CACHE_DIR, which can be shared by concurrent builds
# (e.g. CI jobs on the same runner), so it is only accessed under a lock.
last_toolchain_commit() {
    local repo="$CACHE_DIR/prplos_toolchain_commit"

    mkdir -p "$CACHE_DIR" || return 1
    (
        flock 9 || exit 1
        # A clone that was interrupted (e.g. a cancelled job) leaves a
        # broken repository behind: start over.
        if [ -d "$repo" ] && ! git -C "$repo" rev-parse --is-bare-repository > /dev/null 2>&1 ; then
            dbg "Removing broken clone $repo" >&2
            rm -rf "$repo"
        fi
        if [ ! -d "$repo" ] ; then
            dbg "Cloning $PRPLOS_REPOSITORY into $repo" >&2
            git clone --quiet --bare --filter=blob:none \
                --config gc.auto=0 --config maintenance.auto=false \
                "$PRPLOS_REPOSITORY" "$repo" >&2 || exit 1
        fi
        if ! GIT_NO_LAZY_FETCH=1 git -C "$repo" cat-file -e "${PRPLOS_VERSION}^{commit}" 2>/dev/null ; then
            dbg "Fetching prplOS $PRPLOS_VERSION into $repo" >&2
            git -C "$repo" remote set-url origin "$PRPLOS_REPOSITORY"
            git -C "$repo" fetch --quiet --filter=blob:none origin "$PRPLOS_VERSION" >&2 || exit 1
        fi
        GIT_NO_LAZY_FETCH=1 git -C "$repo" log -1 --format=%H "$PRPLOS_VERSION" -- \
            toolchain/ tools/ feeds.conf.default \
            "${TOOLCHAIN_PROFILES[@]/#/profiles/}"
    ) 9> "$repo.lock"
}

main() {

    if ! command -v uuidgen > /dev/null ; then
        err "You need uuidgen to use this script. Please install it and try again."
        exit 1
    fi

    if ! OPTS=$(getopt -o 'hvc:d:io:r:st:' --long help,verbose,cache:,target-device:,docker-target-stage:,image,prplos-version:,prplos-repository:,shell,tag: -n 'parse-options' -- "$@"); then
        err "Failed parsing options." >&2
        usage
        exit 1
    fi

    eval set -- "$OPTS"

    SUPPORTED_TARGETS="freedom urx_ospv2 urx_osp haze turris-omnia"

    while true; do
        case "$1" in
            -h | --help)                      usage; exit 0; shift ;;
            -v | --verbose)                   VERBOSE=true; shift ;;
            -c | --cache)                     CACHE_DIR="$2"; shift ; shift ;;
            -d | --target-device)             TARGET_DEVICE="$2"; shift ; shift ;;
            --docker-target-stage)            DOCKER_TARGET_STAGE="$2"; IMAGE_ONLY=true; shift 2 ;;
            -i | --image)                     IMAGE_ONLY=true; shift ;;
            -o | --prplos-version)            PRPLOS_VERSION="$2"; shift; shift ;;
            -r | --prplos-repository)         PRPLOS_REPOSITORY="$2"; shift; shift ;;
            -s | --shell)                     SHELL_ONLY=true; shift ;;
            -t | --tag)                       TAG="$2"; shift ; shift ;;
            -- ) shift; break ;;
            * ) err "unsupported argument $1"; usage; exit 1 ;;
        esac
    done

    if [ "$SHELL_ONLY" == true ] && [ "$IMAGE_ONLY" == true ] ; then
        err "--shell and --image cannot be used together."
        usage
        exit 1
    fi

    case "$TARGET_DEVICE" in
        turris-omnia)
            TARGET_SYSTEM=mvebu
            ;;
        haze)
            TARGET_SYSTEM=ipq807x
            ;;
        urx_osp)
            TARGET_SYSTEM=mxl_x86_osp_tb341
            ;;
        urx_ospv2)
            TARGET_SYSTEM=mxl_x86_osp_tb341_v2
            ;;
        freedom)
            TARGET_SYSTEM=qca_ipq95xx
            ;;
        mozart)
            TARGET_SYSTEM=mtk_filogic
            ;;
        *)
            err "Unknown target device: $TARGET_DEVICE"
            info "Currently supported targets are:"
            for i in $SUPPORTED_TARGETS ; do
                info "$i"
            done
            exit 1
            ;;
    esac

    dbg "CACHE_DIR=$CACHE_DIR"
    dbg "PRPLOS_REPOSITORY=$PRPLOS_REPOSITORY"
    dbg "PRPLOS_VERSION=$PRPLOS_VERSION"
    dbg "IMAGE_ONLY=$IMAGE_ONLY"
    dbg "TAG=$TAG"
    dbg "TARGET_SYSTEM=$TARGET_SYSTEM"
    dbg "TOOLCHAIN_PROFILES=${TOOLCHAIN_PROFILES[*]}"

    if [ -n "$TAG" ] ; then
        image_tag="$TAG"
    else
        image_tag="${DOCKER_TARGET_STAGE}-${TARGET_DEVICE}:${PRPLOS_VERSION}"
        dbg "image tag not set, using default value $image_tag"
    fi

    export PRPLOS_REPOSITORY
    export PRPLOS_VERSION
    export TARGET_SYSTEM

    if ! TOOLCHAIN_VERSION="$(last_toolchain_commit)" || [ -z "$TOOLCHAIN_VERSION" ] ; then
        err "Failed to find the prplOS toolchain version for $PRPLOS_VERSION."
        exit 1
    fi
    dbg "TOOLCHAIN_VERSION=$TOOLCHAIN_VERSION"
    PRPLMESH_VERSION="$(git describe --always --dirty)"
    export PRPLMESH_VERSION

    build_directory="$rootdir/build"

    build_image "$build_directory/$TARGET_DEVICE"
    [ $IMAGE_ONLY = true ] && exit $?

    build_prplmesh "$build_directory/$TARGET_DEVICE"
}

VERBOSE=false
IMAGE_ONLY=false
# The prplOS profiles used to build the toolchain of all targets
# ("gen_config.py $TARGET_SYSTEM": the target profiles and the profiles they
# include). A change to any of them selects a new TOOLCHAIN_VERSION, for all
# targets.
TOOLCHAIN_PROFILES=(
    mtk_filogic.yml
    mxl_x86_osp_tb341.yml
    mxl_x86_osp_tb341_v2.yml
    qca_ipq95xx.yml
    secure_boot_emmc.yml
)
CACHE_DIR="${rootdir}/build"
PRPLOS_REPOSITORY='https://gitlab.com/prpl-foundation/prplos/prplos.git'
# prplos latest-24.10_2026-12-04
PRPLOS_VERSION='4e827d1db8efa5a6ea37ff6f30d3e0f4902917f2'
# Lab: libswlc, libswla and pWHM git refs built into the image instead of the
# prplOS feed versions (pWHM !419 + !488 DPP support; the pWHM DPP CCE code needs
# libswlc SWL_STACAP_VENDOR_WFA_DPP_CCE, first released in v5.36.0, while the
# feed pinned by PRPLOS_VERSION has v5.35.1; pWHM main needs swl_lib_updateBus()
# from libswla v3.15.1, the feed has v3.15.0). Set a *_GIT_REF to "" to use the
# feed version.
LIBSWLC_GIT_URL="${LIBSWLC_GIT_URL:-https://gitlab.com/prpl-foundation/prplmesh/pwhm/libraries/libswlc.git}"
LIBSWLC_GIT_REF="${LIBSWLC_GIT_REF-v5.36.0}"
LIBSWLA_GIT_URL="${LIBSWLA_GIT_URL:-https://gitlab.com/prpl-foundation/prplmesh/pwhm/libraries/libswla.git}"
LIBSWLA_GIT_REF="${LIBSWLA_GIT_REF-v3.15.1}"
PWHM_GIT_URL="${PWHM_GIT_URL:-https://gitlab.com/prpl-foundation/prplmesh/pwhm/plugins/pwhm.git}"
PWHM_GIT_REF="${PWHM_GIT_REF-dev-PPM-4328}"
DOCKER_TARGET_STAGE="prplmesh-builder"
SHELL_ONLY=false

main "$@"

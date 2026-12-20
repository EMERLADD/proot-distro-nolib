# Pinned ARM64 rootfs catalogue

[简体中文](pdn-rootfs-sources.zh-CN.md) | English · [README](../README.en.md)

Verified on 2026-10-06. The executable contains these sizes and SHA256 values;
mirrors never choose the accepted digest at runtime. This project downloads
upstream rootfs archives without depending on Termux builds or runtime files.
Archives are not bundled into the executable or committed to this repository.

| Name | Artifact | Bytes | SHA256 |
| --- | --- | ---: | --- |
| alpine | alpine-minirootfs-3.24.2-aarch64.tar.gz | 4028030 | `9bf70a7f18ea44094cbb5f70c58f9af129c8214745743db0e68e5502cc2ce773` |
| ubuntu | ubuntu-base-24.04.5-base-arm64.tar.gz | 29936675 | `a91d5a93010193712d346d761372b7c9db6dfcf093893161c64ca107f05914f2` |
| debian | trixie/slim/oci/blobs/rootfs.tar.gz | 30200282 | `bbeda6b4abb749f743f4547ef5a28070a14de8caef211daa5afb78d5b5fa21ba` |
| arch | ArchLinuxARM-2026.08-aarch64-rootfs.tar.gz | 829367415 | `42a4eeaa038994ffd31fa173256ef2f0ef511358eeb41b9ea1f8626391b9b319` |

## Ubuntu

[Canonical Ubuntu Base release directory](https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/)
provides the ARM64 archive and [SHA256SUMS](https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/SHA256SUMS).
The downloaded archive matched that SHA256. TUNA and USTC mirror the same
`ubuntu-cdimage/ubuntu-base/releases/24.04/release/` path; package repositories
use `ubuntu-ports`, not the amd64 Ubuntu archive.

## Debian

[debuerreotype/docker-debian-artifacts](https://github.com/debuerreotype/docker-debian-artifacts)
provides the rootfs used for official Debian container images. This catalogue
pins the arm64v8 build at commit `cf1f4a45447842b45e9952e0f018ae734a7341c7`
(20261005, debuerreotype 0.17), with the `trixie/slim/oci/blobs/rootfs.tar.gz`
artifact. Its size and SHA256 matched the layer descriptor in the
[pinned OCI manifest](https://raw.githubusercontent.com/debuerreotype/docker-debian-artifacts/cf1f4a45447842b45e9952e0f018ae734a7341c7/trixie/slim/oci/blobs/image-manifest.json).
The built-in Debian installer downloads only the rootfs gzip layer.
The current downloader uses one official route to the immutable upstream
commit. No verified independent domestic mirror of this artifact is configured.

## Arch Linux ARM

The [official download documentation](https://archlinuxarm.org/about/downloads)
identifies the AArch64 platform and release signing key. The catalogue uses
`os/multi/ArchLinuxARM-2026.08-aarch64-rootfs.tar.gz`, not a mutable `latest`
filename. The fetched archive's detached signature was verified with the
[official build-system key](https://archlinuxarm.org/about/package-signing),
fingerprint `68B3537F39A313B3E574D06777193F152BDBE6A6`; its SHA256 is pinned above.

The configured mirrors supply the same pinned archive. The full archive
includes kernel/firmware packages and expands to roughly 2 GiB.

## Alpine and updates

Alpine retains the [official minirootfs](https://dl-cdn.alpinelinux.org/alpine/v3.24/releases/aarch64/)
and five-source configuration from v0.3.1. The default fallback order is fixed.

## Choosing a mirror

For a built-in distro, a named mirror limits downloads to that source.
With `pdn install alpine --mirror auto`, PDN sends parallel HTTPS HEAD
requests to the catalogue URLs and tries the first HTTP 200 or 206 response
first. The probes share a 2.5 second budget, though synchronous DNS can
delay completion. HEAD latency does not predict download throughput.
If no probe succeeds, PDN uses the default order. If the preferred source
fails download or verification, PDN tries the remaining sources in their
original order. Single-source installs skip probing. The Android SDK accepts
`install("alpine", mirror = "auto")`. OCI mirrors still specify a registry.


Retired upstream archives require a PDN update; the installer never silently accepts a new checksum. Software inside downloaded distributions remains governed by its upstream licenses.

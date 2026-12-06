# atom (Redmi 10X Pro 5G) LineageOS 21 构建问题记录

日期：2026-12-14
环境：Ubuntu 20.04，4 核 / 15.4 GB RAM，无外网（DNS 不可用）
源码：`~/android/lineage`，分支 `lineage-21.0`，release config `ap2a`
构建脚本：`~/build_rom.sh`（`source build/envsetup.sh` → `lunch` → `make bacon`）

以下按出现顺序记录实际踩到的问题、根因和处理方式。

## 1. `lunch lineage_atom-user` 报 Invalid lunch combo

现象：

```
Invalid lunch combo: lineage_atom-user
Valid combos must be of the form <product>-<release>-<variant>
```

根因：本树的 `build/envsetup.sh` 是 AOSP 14 的三段式组合，必须要 `<product>-<release>-<variant>`，
`build/make/core/release_config.mk` 在 `TARGET_RELEASE` 为空时直接报错。LineageOS 的 release
名来自 `vendor/lineage/vars/aosp_target_release`，本树为 `ap2a`。

处理：组合改为 `lineage_atom-ap2a-user`（脚本里从
`vendor/lineage/vars/aosp_target_release` 读取，不写死）。

## 2. lunch 失败被管道吞掉，回退链失效

原写法：

```bash
lunch lineage_atom-trunk_staging-user 2>&1 | tail -5 || lunch lineage_atom-user 2>&1 | tail -5 || ...
```

管道退出码取自 `tail` 而不是 `lunch`，所以第一项失败也返回 0，后面的 `||` 回退永远不触发，
`set -e` 也拦不住。

处理：改为循环尝试候选组合，直接判断 `lunch` 的退出码，失败时才 `tail` 日志。

## 3. `make bacon` 失败不会中断脚本

`make bacon 2>&1 | tee ~/build.log | tail -20` 同样吞掉 make 的退出码。

处理：脚本加 `set -o pipefail`，并用 `${PIPESTATUS[0]}` 取 make 的真实退出码，最后以该码退出。

## 4. 后台构建进程被回收

`nohup bash build_rom.sh &` 起出来的进程在启动它的 shell 退出后被干掉（进程组被回收），
表现为日志停在 lunch 阶段且进程消失。

处理：`setsid nohup bash ~/build_rom.sh > ~/build_run.log 2>&1 < /dev/null &`，新会话独立运行。

## 5. lunch 报 "Don't have a product spec for 'lineage_atom'"

```
** Don't have a product spec for: 'lineage_atom'
** Do you have the right repo manifest?
```

这是二次包装后的错误，真实原因在 product config 阶段就被吞掉了，需要在
`out/dumpvars-*.log` 或 lunch 的完整输出里看：

```
In file included from build/make/core/config.mk:380:
In file included from build/make/core/envsetup.mk:369:
In file included from build/make/target/product/telephony_vendor.mk:21:
device/xiaomi/atom/device.mk:355: error:  vendor/xiaomi/atom/atom-vendor.mk does not exist..
```

根因：`device.mk` 第 355 行 `inherit-product vendor/xiaomi/atom/atom-vendor.mk`，
但 `vendor/xiaomi` 整个目录不存在，product 无法注册，lunch 自然找不到 product spec。

`.repo/local_manifests/atom.xml` 里只有 device tree、MTK sepolicy、kernel 三项，没有任何
vendor blob 仓库，所以 `repo sync` 正常完成也不会带上 `vendor/xiaomi/atom`。

## 6. 无法自动补齐 vendor blob

- `roomservice`：`Device atom not found. Attempting to retrieve device repository from LineageOS Github` →
  `Failed to fetch data from GitHub`。
- 本机完全无外网：`github.com` / `raw.githubusercontent.com` DNS 解析超时（沙箱内外均如此），
  `curl -I https://github.com` 返回 000。
- `adb` 未安装，无法用 `extract-files.sh`（不带参数时走 adb）从真机拉取。

结论：离线环境下只能从本地 OTA 包提取 blob。

## 7. 从 OTA 包提取 blob 的工具缺口

使用的包：`Flashable-lineage-21.0-20240810-free-atom.zip`（815 MB，A-only 块 OTA）

```
product.new.dat.br  212 MB
system.new.dat.br   591 MB
system.transfer.list / product.transfer.list
boot.img / dtbo.img / recovery.img / vbmeta.img / unsparse_super_empty.img
```

没有 `vendor.new.dat.br`，即 vendor 内容在 system 分区内（A-only，非动态分区独立 vendor）。

`extract-files.sh` 的第一个非选项参数可以直接传 zip 路径（`tools/extract-utils/extract_utils.sh`
里对 `payload.bin` 和 `*.new.dat.br` 都有分支，`sdat2img.py` 已在 `tools/extract-utils/` 内）。

缺的工具：

| 工具 | 状态 | 用途 |
| --- | --- | --- |
| `brotli` | 缺失 | 解 `*.new.dat.br` |
| `python` | 缺失（只有 `python3`） | `extract_utils.sh` 调用 `python sdat2img.py` |
| `ota_extractor` | 缺失 | 仅当包为 `payload.bin` 格式时需要 |
| `simg2img` | 缺失 | 旧格式 sparse image |

apt 缓存（453 个 deb）里没有 brotli 相关包，离线无法安装。

处理方案（待执行）：
- `~/bin/python` 软链到 `python3`，满足脚本调用；
- `brotli` 用源码树里的 `external/brotli` 直接编译 CLI，不依赖网络；
- 解出 `system.img` 后用 `debugfs` 读取（无需 root 挂载），再交给 `extract-files.sh <dump 目录>`。

## 8. 首次 product config 极慢，容易被误判为卡死

4 核机器上 soong 首次 `dumpvars`（读取 `prebuilts/vndk/*` 大量生成头文件）耗时约 15 分钟，
期间进程 CPU 只有 7% 左右、无子进程、`out/` 体积几乎不涨。

判据：看 `/proc/<pid>/io` 的 `read_bytes` 是否持续增长（实测 20 秒内从 428 MB 涨到 457 MB），
增长即是在正常工作。后续因有缓存会快很多。

## 9. `proprietary-files.txt` 条目过少

当前只有 27 条，且集中在 MTK IMS / 视频编解码相关库
（`libmtk_vt_wrapper.so`、`libimsma*.so`、`mediatk-services.jar` 等），
没有相机、音频、GNSS、传感器等其余 blob。即使补上 `vendor/xiaomi/atom` 让编译通过，
产物也大概率缺功能，需要按 OTA 包重新生成完整的 blob 列表。

## 10. 源码树不完整：43 个项目从未拉取

现象（soong 分析阶段直接失败）：

```
error: external/uwb/src/Android.bp:70:1: "UwbGeneratedPackets_rust" depends on undefined module "pdl_rust_generator_defaults".
error: packages/modules/Bluetooth/system/pdl/hci/Android.bp:66:1: "gd_hci_packets_python3_gen" depends on undefined module "pdl_python_generator_defaults".
error: external/rust/pica/Android.bp:18:1: "libpica_uci_packets" depends on undefined module "pdl_rust_generator_defaults".
```

根因：`.repo/project.list` 里 1433 个项目，有 43 个在工作树上根本不存在，而且
`.repo/projects/<path>.git` 是空仓库（`show-ref` 0 条、`count-objects` 全 0），说明它们
从未被 fetch 过。缺失集合集中在 `external/rust/crates/*`（`syn`、`quote`、`libc`、
`pdl-compiler` 等）、`external/python/*`、`external/regex-re2` 等，
而 `pdl_*_generator_defaults` 正是定义在 `external/rust/crates/pdl-compiler`。

核对命令：

```bash
cd ~/android/lineage
while read -r p; do [ -e "$p" ] || echo "MISSING: $p"; done < .repo/project.list
```

处理：网络可用后补齐

```bash
repo sync -j4 --no-clone-bundle --no-tags --retry-fetches=3 --no-repo-verify
repo sync external/python/cpython3   # 最后一个失败的单独补
```

补完后 1433/1433 齐全，soong 分析通过。

## 11. 用 OTA 包提取 vendor blob

设备树里有 `extract-files.sh`，可以不依赖 adb，直接把 OTA zip 或含 `*.img` 的 dump 目录作为参数。
本次用的包是 A-only 块 OTA（`system.new.dat.br` + `product.new.dat.br`，没有独立 vendor 分区）。

离线环境下需要自己补的工具：

- `brotli` 缺失 → 用源码树里的 `external/brotli` 直接编译 CLI：

```bash
cd ~/android/lineage
gcc -O2 -o ~/bin/brotli external/brotli/c/tools/brotli.c \
    external/brotli/c/common/*.c external/brotli/c/enc/*.c external/brotli/c/dec/*.c \
    -Iexternal/brotli/c/include -Iexternal/brotli/c -lm
```

- `python` 缺失（只有 `python3`）→ `ln -sf /usr/bin/python3 ~/bin/python`
- `sdat2img` 由 `tools/extract-utils/sdat2img.py` 提供，python3 可直接跑
- 镜像内容用 `debugfs rdump` 读取，不需要 root 挂载
- `prebuilts/extract-tools/linux-x86/bin` 里已有 `simg2img`、`lpunpack`、`patchelf-*`、`ota_extractor`

转换与提取：

```bash
mkdir -p ~/atom-dump && cd ~/atom-dump
unzip -o /path/to/Flashable-lineage-21.0-*-atom.zip "system.*" "product.*"
brotli -d system.new.dat.br && brotli -d product.new.dat.br
python3 ~/android/lineage/tools/extract-utils/sdat2img.py system.transfer.list system.new.dat system.img
python3 ~/android/lineage/tools/extract-utils/sdat2img.py product.transfer.list product.new.dat product.img

cd ~/android/lineage/device/xiaomi/atom
chmod +x extract-files.sh setup-makefiles.sh   # 仓库里没有可执行位
PATH=~/bin:$PATH ./extract-files.sh ~/atom-dump
```

结果：生成 `vendor/xiaomi/atom`（`atom-vendor.mk` + 23 个 blob），lunch 随即通过。

## 12. releasekey.pk8 / releasekey.x509.pem 缺失

现象：

```
error: device/generic/goldfish/rro_overlays/ConnectivityOverlay/Android.bp:32:1:
module "goldfish_overlay_connectivity_gsi" variant "android_common":
source path "build/make/target/product/security/releasekey.x509.pem" does not exist
```

goldfish / cuttlefish 的 RRO overlay 也引用这个路径，所以报错会刷一大片。

根因：`lineage_atom.mk` 里 `PRODUCT_DEFAULT_DEV_CERTIFICATE := build/make/target/product/security/releasekey`，
但 AOSP 只自带 `testkey` / `platform` / `shared` / `media` / `networkstack` 等密钥；
`lineage/scripts/lineage-priv-template/releasekey.*` 只是指向 `testkey.*` 的悬空符号链接。

处理（非官方构建用 testkey 签名即可）：

```bash
cd ~/android/lineage/build/make/target/product/security
cp testkey.pk8 releasekey.pk8
cp testkey.x509.pem releasekey.x509.pem
```

## 13. repo sync 因设备树有本地改动而中止

```
error.GitError: Cannot checkout dzw/android_device_xiaomi_atom:
/home/dzw/android/lineage/device/xiaomi/atom/.git: unsupported checkout state
```

设备树里有本地提交（本文档）和 `extract-files.sh` 的权限改动，repo 遇到这种情况会直接中断
整个 sync，导致后面的项目（如 `external/python/cpython3`）没被拉取。

处理：先 `repo sync <指定 path>` 逐个补齐，或把本地改动提交干净后再整体 sync。

## 14. 设备树缺预编译件（.apk/.so/.jar 被 .gitignore 排除）

`.gitignore` 里有 `**/*.so`、`**/*.jar`、`**/*.apk`，注释写着 "generate them from the stock ROM when use them"，
所以这些预编译件不在仓库里，soong 分析时直接报源文件不存在：

```
error: device/xiaomi/atom/prebuilt/EngineerMode/jni/Android.bp:1:1: module "libem_support_jni":
module source path ".../prebuilt/EngineerMode/jni/arm64/libem_support_jni.so" does not exist
error: device/xiaomi/atom/prebuilt/mediatek-ims-jars/Android.bp:19:1: module "mediatek-gwsdv2":
module source path ".../mediatek-ims-jars/mediatek-gwsdv2.jar" does not exist
```

处理：从 dump 出来的 system.img 里用 `debugfs` 直接取（不需要挂载）：

```bash
cd device/xiaomi/atom
IMGD=/home/dzw/atom-dump/system.img

# EngineerMode JNI，arm 与 arm64 都要
for lib in libem_aoltest_jni.so libem_audio_jni.so libem_bleoffload_jni.so \
           libem_support_jni.so libem_wifi_jni.so; do
    debugfs -R "dump /system/lib64/$lib prebuilt/EngineerMode/jni/arm64/$lib" "$IMGD"
    debugfs -R "dump /system/lib/$lib prebuilt/EngineerMode/jni/arm/$lib" "$IMGD"
done

# MTK IMS jar（11 个）
for j in mediatek-carrier-config-manager mediatek-common mediatek-framework mediatek-gwsdv2 \
         mediatek-ims-base mediatek-ims-common mediatek-ims-extension-plugin mediatek-services \
         mediatek-telecom-common mediatek-telephony-base mediatek-telephony-common; do
    debugfs -R "dump /system/framework/$j.jar prebuilt/mediatek-ims-jars/$j.jar" "$IMGD"
done

# apk
debugfs -R "dump /system/priv-app/EngineerMode/EngineerMode.apk prebuilt/EngineerMode/EngineerMode.apk" "$IMGD"
debugfs -R "dump /system/priv-app/ImsService/ImsService.apk prebuilt/ImsService/ImsService.apk" "$IMGD"
```

Lawnchair 的 `prebuilt/Lawnchair/Lawnchair.14.Dev.github.release.apk` 不在 ROM 里，
用 GitHub release 的 `Lawnchair.14.0.0.Beta.3.apk` 顶替（`android_app_import` 会用 platform 证书重签，
签名不影响），如果维护者有约定的版本，直接替换这个文件即可。

## 15. media_profiles_V1_0.xml 引用失效

`device.mk` 里有一条：

```
$(LOCAL_PATH)/configs/media/media_profiles_V1_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml
```

但该文件既没在仓库里（`configs/media/` 只有 7 个 media_codecs*.xml，git 历史里也没有过），
system / system_ext / product 镜像里也找不到（MTK 设备通常放在 stock vendor 分区的 `/vendor/etc/`，
而本 OTA 包不含 vendor 分区）。

处理：注释掉这条拷贝规则，构建才能过；产物会缺 `/vendor/etc/media_profiles_V1_0.xml`，
需要在刷机后从原厂 vendor 补回，否则视频录制/相机 profile 可能异常。

## 16. 刷入后无限重启（bootloop）：property contexts 前缀重复

现象：刷入 20261215 的包后，开机约 3.5 秒自动重启。从 pstore（`/sys/fs/pstore/console-ramoops`）
取到的 init 日志：

```
init: Unable to serialize property contexts: Duplicate prefix match detected for 'vendor.camera.aux.packagelist'
init: Failed to initialize property area
InitFatalReboot: signal 6
```

根因：本仓库 `device/lineage/sepolicy/common/private/property_contexts` 里有

```
vendor.camera.aux.packagelist  u:object_r:vendor_persist_camera_prop:s0  ...
```

而原厂 vendor 分区（本设备 vendor 不在 super 里，沿用 stock）的
`/vendor/etc/selinux/vendor_property_contexts:368` 已定义了同前缀的 `vendor_mtkcam_prop`。
init 初始化 property area 时要求前缀唯一，平台侧与厂商侧撞车就 fatal reboot。

处理：应用本仓库自带的补丁

```bash
cd device/lineage/sepolicy
git am ../../xiaomi/atom/patch/device-lineage-sepolicy@Fix_up_kernel_failure.patch
```

补丁删掉了 `property_contexts` 开头的 4 行冲突条目（提交标题 "Fix up kernel failure"）。

排查时做过全量前缀比对（plat / system_ext / vendor 三方），重复前缀只有这一条，删掉即不再报错。

顺带排除的怀疑项（都不是本次 bootloop 的原因，供以后参考）：

- 删除 5 个往 `/vendor` 安装的模块：实测这些模块往 `/vendor` 的安装项为 0，删除后照样重启
- `SELINUX_IGNORE_NEVERALLOWS`：plat_sepolicy.cil 的 sha256 与可用参考 ROM 完全一致
- 预编译 kernel / dtb：与参考 ROM 逐字节相同
- androidx 的 `dont_merge_manifests`

## 17. system 分区写满，装不进 GApps；在 recovery 里原地改文件把分区写坏

本设备没有独立的 system_ext 分区（`TARGET_COPY_OUT_SYSTEM_EXT := system/system_ext`），
system_ext 的内容直接落在 system 镜像里；system 镜像按内容出图后接近写满，剩余空间为 0：

- 想改 `/system/system_ext/etc/selinux/system_ext_property_contexts` 必须先腾出空间；
- 在 recovery 里用 shell 原地删行时（分区 100% 满 + 无 journal + SELinux enforcing），
  文件被截断成 0 字节，开机必然再次失败，**只能整包重刷才能恢复**。

结论：这类改动不要在设备上原地做，改源码重出包。

处理：`BoardConfig.mk` 增加两行，给 system / product 留出空间

```make
BOARD_SYSTEMIMAGE_PARTITION_SIZE := 3221225472
BOARD_PRODUCTIMAGE_PARTITION_SIZE := 1073741824
```

空间核算（super 动态分区）：

| 项 | 字节 |
| --- | --- |
| `BOARD_SUPER_PARTITION_SIZE` | 9126805504 |
| `BOARD_MAIN_SIZE`（main 组上限） | 9124708352 |
| system | 3221225472（3 GiB） |
| product | 1073741824（1 GiB） |
| vendor | 1456140288（stock 尺寸） |
| 合计占用 | 5751107584（5.36 GiB） |
| 余量 | ≈ 3.1 GiB |

注意：

- 改了动态分区尺寸后必须刷**完整包**（不能刷增量），包内 `dynamic_partitions_op_list` 会带
  `resize system 3221225472`，super 里的逻辑分区按新尺寸重建；
- 之后装 GApps（MindTheGapps 14 arm64）也是往 system 里写，靠的就是这 1.6 GiB 左右的余量。

## 18. 同一个 out/ 并发起两次 make：out/.lock 超时，日志 inode 被删

现象：第二次启动编译 14 秒就结束，日志只有两行

```
Waiting up to 10s to lock out/.lock to ensure no other Soong process is running in the same output directory
Tried to lock out/.lock, but timed out polling every 1s until 10s . Make sure no other Soong process is using it
#### failed to build some targets (14 seconds) ####
```

根因：上一次 `setsid` 起的 soong_ui 还没退出，仍持有 `out/.lock`；第二个只能等锁，10 秒超时即退出。

更麻烦的是随后 `rm` 了被占用的 `build_fix.log`：正在运行的 soong_ui 的 stdout 仍指向已删除的
inode，`tail` 那个路径永远看不到新内容，容易误判为卡死。

判据与补救：

```bash
readlink /proc/<soong_ui_pid>/fd/1        # 末尾带 " (deleted)" 就是这种情况
cp /proc/<soong_ui_pid>/fd/1 /home/dzw/bf.log
tail -c +$(( $(stat -c%s /home/dzw/bf.log) + 1 )) -f /proc/<soong_ui_pid>/fd/1 >> /home/dzw/bf.log &
```

结论：起新构建前先 `pgrep -af 'soong_ui|soong_build|ninja'` 确认没有残留，
不要删除正在写的日志文件。

## 19. soong 分析阶段把 4 核 / 15.4 GB 机器压满

- `out/soong/build.lineage_atom.ninja` 有 3.75 GB（本树模块多，Linux 上单个 ninja 文件）；
- `soong_build.bin` 峰值 RSS 约 14 GB，机器 15.4 GB 内存直接进入 swap；
- `load average` 一度 140+，`/proc/<pid>/task/*` 里上百个线程处于 D 状态，整体看起来像卡死。

判断是否真的在工作：

```bash
ps -o pid,etime,time,pcpu,rss -p <soong_build_pid>    # TIME 持续增长
cat /proc/<soong_build_pid>/io                        # read_bytes / write_bytes 持续增长
```

两者都在涨就是正常工作，只是慢（实测分析阶段累计 CPU 时间 1.3 小时以上，约 2.2 核）。
同一时间段不要并行跑第二次 `make`，否则内存和 IO 互相拖累，两个都会超时。

## 当前状态

- 源码树 1433/1433 项目齐全，`vendor/xiaomi/atom` 已生成，签名密钥已就位，soong 分析通过，能出包。
- 20261215 的包（system 1.33 GiB）已刷入，因 property contexts 前缀重复 bootloop（第 16 节）。
- 已应用 sepolicy 补丁、把 system 扩到 3 GiB / product 1 GiB（第 16、17 节），正在重编完整 OTA；
  产物验收（分区尺寸、`resize system`、`system_ext_property_contexts` 不再含冲突条目、e2fsck）通过后再刷机。

## 2026-12-16 启动失败真正根因：tethering BPF 程序无法加载（与分区扩容无关）

### 结论
`lineage_atom` 刷入后「logo → 黑屏 → logo」无限重启，**根因不是 3 GiB 分区扩容、不是 sepolicy 前缀冲突**，而是
Android 14 自带的 `netbpfload` 无法把 tethering APEX 里的 BPF 程序加载进这台机器的 **4.14.186 原厂内核**，
`bpfloader` 服务带 `reboot_on_failure`，于是 init 直接触发重启。

### 证据
1. pstore（/sys/fs/pstore/console-ramoops，从 recovery 读出）：
   ```
   [7.58] NetBpfLoad: write('/proc/sys/kernel/unprivileged_bpf_disabled','0\n') -> Invalid argument
   [27.60] init: Service bpfloader has 'reboot_on_failure' option and failed, shutting down
   ```
   两者间隔正好 20 秒 —— 对应 `NetBpfLoad.cpp` 中 `loadAllElfObjects()` 失败分支里的 `sleep(20)`：
   `=== CRITICAL FAILURE LOADING BPF PROGRAMS FROM <dir> ===`（"probably missing kernel options or patches"）。
   注：`unprivileged_bpf_disabled` 写失败是无害的（源码中仅 <5.13 内核才要求成功）。

2. 在 recovery 中用 chroot + 设备内核 + 手工搭 `/apex/com.android.tethering` + bpffs 复现：
   `chroot /tmp/cr /system/bin/netbpfload` 退出码 **2**，正是 `loadAllElfObjects` 失败。
   加载器日志（logd 可读）显示它在逐个加载
   `offload@btf.o`、`netd_shared/netd.o`、`net_shared/{block,clatd,dscpPolicy}.o` 时失败，
   这些对象均声明 `bpfloader_min_ver = 19/25`（较新的 BPF 特性）。
   recovery 内核 `zcat /proc/config.gz` 中 `CONFIG_BPF/BPF_SYSCALL/CGROUP_BPF/BPF_JIT` 均已开启，
   说明缺的是**具体 helper / 校验器 backport**，不是 BPF 总开关。

3. 与"曾能开机"的参考包 `Flashable-lineage-21.0-20240810-free-atom.zip` 逐项比对：
   内核 md5 完全相同（4.14.186，`CONFIG_BPF_SYSCALL` 等全开）、`plat_sepolicy.cil` 相同、
   `bpfloader` 相同、`/system/etc/bpf/*.o` 逐字节相同、tethering APEX 内除 `netd.o` 外全部相同。
   → 我们的构建与"能开机的那版"功能等价，问题在"Android 14 + 原厂 4.14 内核"这一层。

### 已在 recovery 里验证过的无效假设
- 3 GiB 扩容 / 缩回 1.33 GiB（对照包 `-nosize`）→ 同样失败。
- property_contexts 前缀重复（已用补丁消除，plat∩system_ext∩vendor 两两无交集）→ 仍失败。
- AVB / vbmeta → 用户已确认不禁用 AVB 也起不来。
- 分区镜像完整性（`unzip -t`、`e2fsck -fn`）→ 全部正常。

### 复现/取证手法（可复用）
- recovery 里 `adb` + `logcat` 是活的，`/dev/socket/logd` 存在 → ALOG 可完整读取。
- 手工 chroot 跑加载器：tmpfs 作根 + bind `system`/`bin`(linker64)/`apex/com.android.tethering`
  + `mount -t bpf bpf /sys/fs/bpf` 并**单独 bind 进 chroot**（`--bind` 不包含子挂载）。
- 注意：内核 `dmesg` 对 `/dev/kmsg` 写入有硬限流（"N output lines suppressed due to ratelimiting"），
  日志要用 `logcat` 取，别看 dmesg。

### 下一步方向
- 在不改内核的前提下，这套 Android 14 ROM 无法在此内核启动 → 需要带 BPF backport 的自制内核，
  或改用与该 4.14 内核匹配的旧版本 ROM（Android 12/13 基线）。
- 想进一步确认：刷 `Flashable-lineage-21.0-20240810-free-atom.zip`，若同样卡 logo 循环即闭环。

### 2026-12-16 参考包复测：设备与内核完全正常

- 刷 `Flashable-lineage-21.0-20240810-free-atom.zip` 后首次启动会「转一会儿 → 进 recovery」：
  pstore 显示 `init: reboot: Restarting system with command 'recovery'`（11.00 s），
  之前是 `vold: keystore2 ... error -33` / `decryptWithKeystoreKey failed` / `cryptfs enablefilecrypto Failed`
  → `/data`、`/metadata` 里残留了其它 ROM 的 FBE 密钥 blob。
- 在 recovery 里用 `mke2fs -t ext4 -F` 重建 `/dev/block/by-name/userdata` 与 `/dev/block/by-name/metadata`
  （fstab.mt6873 中两者均为 ext4，userdata 带 `fileencryption=aes-256-xts:aes-256-cts:v1`、
  `checkpoint=block`、`reservedsize=128m`），**之后参考包正常开机进入系统**。
- 同时该 pstore 中**没有**出现 bpfloader 的 20 秒停滞与 `reboot_on_failure`，
  说明参考包能正常加载 tethering BPF 程序 —— 内核（`4cea5468…`，与源码树预编译内核字节相同）无问题。
- 结论：`lineage_atom` 自编包卡在 bpfloader 属于**构建产物差异**，与分区扩容、sepolicy 补丁、设备固件、
  以及 MIUI 版本均无关（两个加载器只读 `/apex/com.android.tethering/etc/bpf*` 和 `/system/etc/bpf*`，不读 `/vendor`）。
- 待验证的差异点：本构建为 `lunch lineage_atom-ap2a-user`（`ro.build.type=user`、`ro.debuggable=0`），
  参考包为 userdebug 特性（adb 直接可用）。
- 经验：跨 ROM 反复刷机后务必同时重建 `/data` 与 `/metadata`，否则新 ROM 会因 FBE 密钥不匹配主动 reboot 到 recovery。

## 2026-12-16 追加：为什么拦不住重启（netbpfload 的 rc 不可改）

### 现象
- 手动注释 `/system/etc/init/netbpfload.rc` 里的 `reboot_on_failure`（已确认写入成功、diff 只改一行）
- 重启后依然：`[7.5s] NetBpfLoad 失败 → [27.6s] init reboot`
- `/data/property/persistent_properties` 中记录：
  `persist.sys.boot.reason = reboot,bpfloader-failed`

### 根因
`bpfloader` 这个 service 定义里带 `updatable` 标记：

```
service bpfloader /system/bin/netbpfload
    ...
    updatable
```

带 `updatable` 的服务，init **只从 APEX 内部的 rc 加载**（`/apex/com.android.tethering/etc/init/netbpfload.rc`），
`/system/etc/init/netbpfload.rc` 那份被忽略。所以改 system 里的文件不会生效。

### 为什么不能改 APEX
`ro.apex.updatable=true`，APEX 有签名校验。要改 APEX 内的 rc 必须：
1. 解包 → 改 rc → 重打包 `apex_payload.img`
2. 用自签密钥重签 APEX
3. 同时替换 `/system/etc/security/apex/com.android.tethering.pubkey`

成本高、风险大，而且**只为了让设备别重启**，并不解决 BPF 加载失败本身。

### 尝试过但无效的“日志自救”方案
| 方案 | 结果 |
|---|---|
| `persist.logd.logpersistd=logcatd` + 预建 `/data/misc/logd`（uid logd 1036, 0770） | 目录为空，enforcing SELinux 下 logpersister 未写入 |
| `ro.debuggable=1` + `persist.sys.usb.config=adb` | adb 未起来：`sys.usb.configfs` 由 vendor/framework 置位，早启动阶段拿不到 |
| 读 `expdb`（MTK 持久日志）前 12 MB | 无 `NetBpfLoad`/`bpfloader` 记录 |
| `pstore/console-ramoops` | 只在 panic 时写入；本次是正常 `reboot`，ramoops 保留的是更早那次 panic（时间戳 2.149850 与旧记录完全一致可证） |

### nosize 包的打包缺陷（重要）
`lineage-21.0-20261215-UNOFFICIAL-atom-nosize.zip` 的 system 镜像与分区尺寸不一致：

```
镜像 ext4 块数        : 342,797 块  (1,403,836,672 B)
dm 分区实际可用块数    : 340,278 块  (1,393,778,688 B)
差                    :   2,519 块  (约 10.3 MB)
分区内可用空间        :     1,042 块
```

后果：ext4 认为末尾还有空闲块，但那些块落在分区边界之外，任何写入都返回
`No space left on device`（实测：写 4,617 字节的文件失败，`df` 却报 4 MB 可用）。
这也是 nosize 包刷入后行为异常（init 2.15 s 自杀 / `Attempted to kill init`）的直接原因。

对照：3G 包声明的 `resize system 3221225472` 与镜像一致，可用空间 1.6 GB，正常。

### 结论
自编包在本机无法启动的根因链已经闭合：
1. `property_contexts` 前缀重复 → 已修复（commit 731c7a4）
2. `netbpfload` 加载 tethering APEX 的 BPF 程序失败 → 4.14.186 原厂内核缺所需 helper/校验器 backport
3. 失败后 `reboot_on_failure` 位于**签名 APEX** 内的 rc 中，无法通过改 system 镜像绕过
4. nosize 包的镜像/分区尺寸不一致是另一个独立缺陷，会额外造成 init 早期崩溃

参考包（`Flashable-lineage-21.0-20240810-free-atom.zip`）在清空 `/data` 与 `/metadata` 后可正常开机，
说明设备、内核、TEE 均无问题，差异只在自编包的系统镜像内容上。

## 2026-12-16 分区容量测算（含 MindTheGapps）

### 依据
`MindTheGapps-14.0.0-arm64-20250203_200051.zip`：压缩包 411.5 MB，解压后 **1,026.2 MB**，分布：

| 目标 | 解压后 | 说明 |
|---|---|---|
| `system/product/` | 1,008.5 MB | 进入 product 分区 |
| `system/system_ext/` | 16.2 MB | 本机无独立 system_ext 分区，实际落在 system |
| `system/addon.d/` + 其他 | < 2 MB | — |

设备实测占用（3 GiB 包状态下）：

| 分区 | 已用 |
|---|---|
| system | 1,333 MB（1,365,212 KB）|
| product | 461 MB（471,792 KB）|

### 计算
- product 需 ≥ 461 + 1,008.5 ≈ 1,469.5 MB（含 ext4 元数据 ≈ 1,545 MB）
- system 需 ≥ 1,333 + 16.2 ≈ 1,349 MB（含元数据 ≈ 1,420 MB）

### 结论配置
```makefile
BOARD_SYSTEMIMAGE_PARTITION_SIZE := 2147483648     # 2 GiB
BOARD_PRODUCTIMAGE_PARTITION_SIZE := 2147483648    # 2 GiB
```
装完 GApps 后：system 占 66%（余 699 MB），product 占 72%（余 578 MB）。

super 预算：2,147,483,648 + 2,147,483,648 + vendor 1,456,140,288 = **5,751,107,584 字节**，
上限 9,124,708,352，剩余 3.14 GiB。

### 注意
- 不需要 3 GiB system（实测仅 1,333 MB）
- GApps 必须在 ROM 之后刷，且 product 已扩到 2 GiB
- 后续若刷入把 product 缩小的包，product 内 GApps 会被截断
- 尺寸写回 BoardConfig 后，`dynamic_partitions_op_list` 与镜像尺寸严格一致，可避免 nosize 包那种「镜像比分区大 10 MB」的缺陷

## 2026-12-16 定位并修复：tethering BPF map 尺寸

### 定位过程
1. `Tethering/bpf_progs` 路径不存在，真正的源码在 `packages/modules/Connectivity/bpf_progs/`
2. 用正确路径查 `git log --since=2024-08-01 -- bpf_progs`，只有 **1 条**提交：
   `9249d02183 Firewall: More apps/uids again`（author 2023-11-07，**committer 2024-10-30**）
3. `git merge-base --is-ancestor 9249d02183 238934f4c3` → **不在** 2024-06-15 的合并点里，
   确认它是参考包（2024-08-10）之后才进入本分支的
4. `bpf_progs/Android.bp` 自 2024-08 起 0 次修改 → 编译参数未变，差异只能来自头文件常量

### 该提交的改动（仅 netd.h 两行）
```diff
-static const int UID_COUNTERSET_MAP_SIZE = 4000;
+static const int UID_COUNTERSET_MAP_SIZE = 20000;
-static const int UID_OWNER_MAP_SIZE = 4000;
+static const int UID_OWNER_MAP_SIZE = 20000;
```

### 与现象的吻合点
- 改的是 BPF map 的 `max_entries` → 常量落在 `.rodata`/`.data` → **netd.o 大小不变、md5 变化**（与实测一致）
- map 内存需求放大 5 倍；4.14 内核上 BPF map 走 `RLIMIT_MEMLOCK` 记账（无 cgroup 记账），
  map 创建失败 → libbpf 报错 → `loadAllElfObjects()` 失败 → bpfloader 退出 → `reboot_on_failure`
- 该提交说明里写的前提是「libbpf 会自动放大约束，**针对不使用 cgroup 记账的内核**」，在 4.14 上未必成立

### 修复
把两个常量改回 4000（等同 AOSP 默认值），`git diff` 的 blob 由 `dc963ec0f3` 回到 `67c86e0ba0`，
即与 2024-08 参考包时期的文件**逐字节一致**。

### 附带确认的事实
| 仓库 | 2024-08 之后与 BPF 相关的提交 |
|---|---|
| packages/modules/Connectivity/bpf_progs | 1（即上面这条）|
| system/netd | 0（仅 2 条 DNS/VPN 提交）|
| system/bpf/progs | 0 |
| external/libbpf | 无变更（HEAD 2023-11-14）|
| prebuilts/clang | 无变更（HEAD 2024-03-01，与参考包同期）|

因此源码层面的差异**只有**这一个提交，无需回退整个 Connectivity，更不需要整树 checkout。

## 2026-12-17 已知问题：userdebug 变体 init 以退出码 127 自杀

### 现象
用 `lineage_atom-ap2a-userdebug` 编出的包刷入后无限重启，pstore 每次启动内容逐字节相同：

```
[    2.149850] Kernel panic - not syncing: Attempted to kill init! exitcode=0x00007f00
[    2.151789]  SyS_exit_group+0x0/0x10
```

`exitcode=0x7f00` = init 调用 `exit_group(127)`；早于 bpfloader（2.6 s），也早于任何 init 日志输出，
所以 pstore 里没有任何 `init:` 行，adb 也从未起来。

### 已验证不是这些原因
| 检查项 | 结果 |
|---|---|
| 镜像完整性 | system 2 GiB / 已用 1.3 GB / 可用 633 MB，正常 |
| `/system/bin/init` | 3,118,200 B，`interpreter /system/bin/bootstrap/linker64`，与 user 版（3,113,952 B）同类，非异常 |
| `bootstrap/linker64` | 存在，2,176,976 B |
| init 的 NEEDED 库 | 20 个全部在位（libbase/libc++/libcutils/libfs_mgr/liblp/libselinux/libunwindstack…）|
| APEX | 31 个全在（tethering 实际文件名是 `com.android.tethering.capex`）|
| `/system/etc/bpf` | 程序对象齐全 |

### 归属判定
| 包 | 变体 | init 阶段 | 失败点 |
|---|---|---|---|
| 22:38 老包 | user | 正常 | 3.48 s `Duplicate prefix match` |
| 3G 包 | user | 正常 | 2.6 s `NetBpfLoad` 失败 |
| nosize 包 | user | 崩溃 | 2.15 s（system 写入截断所致）|
| 20261216 包 | **userdebug** | **崩溃** | **2.149 s exit 127** |

结论：user 变体 init 稳定可用；**userdebug 变体的 init 存在独立缺陷**，与 netd.h 修复无关。
主线验证继续用 user 变体，此问题留待后续单独排查。

## 2026-12-17 BPF 加载失败诊断插桩（为拿 pstore 证据）

### 问题
`netbpfload` 内部已有完整 ALOG 日志（`system/bpf/libbpf_android/Loader.cpp` 的
`loadProg`/`loadCodeSections` 每个失败分支都有 ALOGE），但 **ALOG 只进 logd**，
早期启动阶段 logd 未就绪或日志未落盘，pstore 里什么也拿不到。

### 插桩内容（仅诊断，不影响功能）
1. `system/bpf/libbpf_android/Loader.cpp`
   `packages/modules/Connectivity/netbpfload/NetBpfLoad.cpp`
   各插入一段 `XLogF()`，把 `ALOGE`/`ALOGI` **同时镜像到 stderr**（前缀 `XBPF `），
   随后 `#undef ALOGE/ALOGI` 并重定义为 `XLogF`，原有所有日志点自动生效。
2. `packages/modules/Connectivity/netbpfload/netbpfload.mainline.rc`
   在 `user root` 后加 `stdio_to_kmsg`，使服务的 stdout/stderr 直接写入内核日志。

### 预期效果
加载失败时 pstore 里会出现形如：
```
XBPF Failed to load object: /apex/com.android.tethering/etc/bpf/net_shared/netd.o, ret: ...
XBPF create /sys/fs/bpf/... -> -1 [22:Invalid argument]
```
即可直接定位到具体对象、具体 program、以及 errno（含 libbpf 打印的 verifier 日志）。

### 注意
`stdio_to_kmsg` 与 stderr 镜像都是纯诊断手段，验证通过后可保留或移除。

## 2026-12-17 pstore 一直是陈旧数据的判定 + 强制 panic 方案

### 判定 pstore 陈旧的依据
`console-ramoops` 的 md5 在多次启动、多次换包后始终是 `79e6401eea17fc60d14ac6c921624f62`，
内容里 `mrdump: add MSDC:0xffffff94e62af6b4` 这类**内核指针值**也完全一致——
新抓取的 panic 不可能复现同一指针，因此这份日志来自很早以前的一次 panic（nosize 包），
此后每次启动只是 pstore 重新注册文件（mtime 变化），内容并未刷新。

同时 `/proc/last_kmsg`（37,720 字节）与 `expdb` 里也只有同一次旧记录，expdb 内仅有 GZ/TEE 的 log。

### 由此推得的结论
本次启动若 init 真的在 2.149 s 自杀，内核必然 panic，pstore 一定会被覆盖。
它没有被覆盖 → **当前包没有 panic，是 init 主动执行 reboot**，即 `reboot_on_failure reboot,bpfloader-failed` 那条路径。
也就是说：加载器确实失败了，只是日志无处可存。

### 方案：让加载失败强制 panic
`netbpfload` 失败分支原本是 `sleep(20); return 2;`，改为：

```cpp
fprintf(stderr, "XBPF CRITICAL: bpf load failed, forcing kernel panic for pstore\n");
sleep(1);
open("/proc/sysrq-trigger") 写入 "c"     // syrq=1，可触发真实 panic
syscall(__NR_reboot, ..., "panic")       // 兜底：MTK 按 panic 走 aee/mrdump
```

配合此前的 `stdio_to_kmsg` + `ALOGE→stderr` 镜像，panic 时 pstore 会完整保存本次内核日志，
其中包含形如 `XBPF Failed to load object: .../netd.o, ret: -22` 的定位信息。

### 判读方式
| 新 pstore 现象 | 结论 |
|---|---|
| 出现 `XBPF Failed to load object: ...` | 加载器跑到了，失败在具体对象/program |
| 出现 `XBPF CRITICAL: ...` 但无 Failed 行 | 失败在更早的分支（目录创建、JIT 开关等）|
| 完全没有 `XBPF` 行 | 服务根本没启动，问题在 init / APEX 挂载阶段 |

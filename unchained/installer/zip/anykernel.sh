### AnyKernel3 Ramdisk Mod Script
## osm0sis @ xda-developers
## Unchained9810 for the Galaxy Note 9 (SM-N960F), based on xxTR v46 by xxmustafacooTR.
## It brings its kernel and its device tree, no other kernel has to be installed before.
## The ramdisk with Magisk stays as it is. If xxTR's start script is there
## (/odm/etc/init/init.services.rc), only the lines that raise the CPU clocks are taken out.

### AnyKernel setup
# global properties
properties() { '
kernel.string=Unchained9810 @VERSION@ for the Galaxy Note 9
do.devicecheck=0
do.modules=0
do.systemless=0
do.cleanup=1
do.cleanuponabort=1
supported.versions=
supported.patchlevels=
supported.vendorpatchlevels=
'; } # end properties


### AnyKernel install
# boot shell variables
BLOCK=/dev/block/platform/11120000.ufs/by-name/BOOT;
IS_SLOT_DEVICE=0;
RAMDISK_COMPRESSION=auto;
PATCH_VBMETA_FLAG=auto;

# import functions/variables and setup patching - see for reference (DO NOT REMOVE)
. tools/ak3-core.sh;

# phone check: the bootloader knows the real model, the ROM may say something else
model=$(getprop ro.boot.em.model 2>/dev/null);
[ "$model" ] || model=$(grep -o 'androidboot.em.model=[^ ]*' /proc/cmdline 2>/dev/null | cut -d= -f2);
loader=$(getprop ro.boot.bootloader 2>/dev/null);
[ "$loader" ] || loader=$(grep -o 'androidboot.bootloader=[^ ]*' /proc/cmdline 2>/dev/null | cut -d= -f2);
case "$model$loader" in
  *N960F*|*N960N*) ui_print "Phone: $model $loader";;
  *) abort "This kernel is only for the Galaxy Note 9 with Exynos 9810. This phone says \"$model\" \"$loader\". Nothing was changed.";;
esac;

# boot install
split_boot; # the ramdisk is not unpacked, so it stays as it is

cd $SPLITIMG;
[ -f kernel ] && [ -f ramdisk.cpio ] && [ -f extra ] || abort "This boot image has no kernel, ramdisk or device tree of its own. Nothing was changed.";

old=$(strings kernel 2>/dev/null | grep -m1 'Linux version [0-9]');
[ "$old" ] || old=$(grep -a -o -m1 'Linux version [0-9][^(]*' kernel);
ui_print "Now installed: $(echo "${old:-Linux version unknown}" | cut -d' ' -f3)";
case "$old" in
  *xxTR*|*Insomniac*|*Unchained*) family=1;;
  *) family=;;
esac;

# the kernel starts the init of the ramdisk. Without one the phone would hang
magiskboot cpio ramdisk.cpio "exists init" || abort "The ramdisk of this boot image has no init, so the phone would not start. Install your ROM's own boot image first. Nothing was changed.";

# the ROM: the drivers for Wi-Fi and vibration are those for Android 12 and newer
if grep -qE ' /system(_root)? ' /proc/mounts; then
  for i in /system/build.prop /system_root/system/build.prop; do
    [ "$sdk" ] || { [ -f $i ] && sdk=$(file_getprop $i ro.build.version.sdk) && oneui=$(file_getprop $i ro.build.version.sep); };
  done;
fi;
case "$sdk" in
  [0-9]|[12][0-9]|30) abort "This ROM is older than Android 12 (API $sdk). The kernel needs Android 12 or newer. Nothing was changed.";;
  [0-9]*) ui_print "ROM: Android API $sdk$([ "$oneui" ] || echo ", without One UI. That was not tested")";;
  *) ui_print "ROM: could not be read. It has to be Android 12 or newer";;
esac;

# The device tree names the file system of system, vendor and odm, and there is one for each
# file system. The partitions themselves say which one it has to be.
fs_of() {
  local dev=/dev/block/platform/11120000.ufs/by-name/$1;
  [ -e $dev ] || { echo none; return; };
  case "$(dd if=$dev bs=1 skip=1024 count=4 2>/dev/null | od -An -tx1 | tr -d ' \n')" in
    e2e1f5e0) echo erofs; return;;
    1020f5f2) echo f2fs; return;;
  esac;
  [ "$(dd if=$dev bs=1 skip=1080 count=2 2>/dev/null | od -An -tx1 | tr -d ' \n')" = 53ef ] && echo ext4 || echo unknown;
}
fs="$(fs_of SYSTEM) $(fs_of VENDOR) $(fs_of ODM)";
case "$model$loader" in *N960N*) korean=1;; *) korean=;; esac;
if [ ! "$korean" ] && [ "$fs" = "ext4 ext4 ext4" -o "$fs" = "erofs erofs erofs" ]; then
  cp -f $AKHOME/dtb-${fs%% *}.img $AKHOME/dt || abort "The device tree is missing in the zip. Nothing was changed.";
  ui_print "Device tree: Unchained9810, for ${fs%% *}";
elif [ "$family" ]; then
  ui_print "Device tree: the installed one stays ($fs)";
elif [ "$korean" ]; then
  abort "On the SM-N960N xxTR v46 has to be installed first: this zip's device tree was not tested on that model. Nothing was changed.";
else
  abort "No device tree for these file systems of system, vendor and odm: $fs. All three have to be ext4, or all three erofs. Nothing was changed.";
fi;

magiskboot cpio ramdisk.cpio test;
case $? in
  0) ui_print "Root: none found, the phone stays unrooted";;
  1) ui_print "Root: Magisk found, it stays";;
  *) ui_print "Root: the ramdisk was changed by another root tool. It stays as it is, but this was not tested";;
esac;
cd $AKHOME;

# the Selinux mode chosen in the menus is a word of the kernel's own start line. Without menus: permissive
mode=0; what="permissive";
if [ -f /tmp/aroma/selinux.prop ]; then
  case "$(cut -d= -f2 /tmp/aroma/selinux.prop | head -n1)" in
    2) mode=3; what="permissive, apps see enforcing";;
    3) mode=1; what="enforcing";;
    4) mode=4; what="as Android wants it";;
  esac;
fi;
if [ $mode != 0 ]; then
  # "custom_enforcing=0 " becomes "custom_enforcing=$mode "
  magiskboot hexpatch Image 637573746f6d5f656e666f7263696e673d3020 637573746f6d5f656e666f7263696e673d3${mode}20;
fi;
if ! strings Image | grep -q "custom_enforcing=$mode " || strings Image | grep "custom_enforcing=[0-9] " | grep -qv "custom_enforcing=$mode "; then
  abort "The Selinux mode could not be set. Nothing was changed.";
fi;
ui_print "Selinux: $what";

flash_boot; # writes the new kernel and device tree with the old ramdisk
## end boot install


### xxTR's start script
# These lines set the CPU clocks at every start, above stock. Everything else in it stays.
clocks='^[[:space:]]*write[[:space:]]+/sys/(power/cpuhotplug/governor/(dual|triple|quad)_freq|devices/system/cpu/cpufreq/policy[0-9]+/scaling_(max|min)_freq)[[:space:]]';
done=0;
clean_start_script() {
  local rc="$1" keep="${1%/init/*}/init.services.rc.xxTR";
  [ -f "$rc" ] || return 1;
  done=1;
  if ! grep -qE "$clocks" "$rc"; then
    ui_print "Start script: has no CPU clocks, unchanged";
    return 0;
  fi;
  grep -vE "$clocks" "$rc" > $AKHOME/init.services.rc;
  # the old one is kept beside the folder, Android reads only the folder
  if { [ -f "$keep" ] || cp -p "$rc" "$keep"; } 2>/dev/null && cat $AKHOME/init.services.rc > "$rc" 2>/dev/null &&
     cmp -s $AKHOME/init.services.rc "$rc"; then
    ui_print "Start script: raised CPU clocks taken out, the old one is $keep";
  else
    done=2;
  fi;
}
for part in /odm /vendor; do
  byname=$(echo $part | tr a-z A-Z | tr -d /);
  mount | grep -q " $part " || mount $part 2>/dev/null || {
    mkdir -p $part 2>/dev/null;
    mount -t auto /dev/block/platform/11120000.ufs/by-name/$byname $part 2>/dev/null;
  };
  [ -f $part/etc/init/init.services.rc ] || continue;
  mount -o remount,rw $part 2>/dev/null;
  clean_start_script $part/etc/init/init.services.rc;
done;
sync;
[ $done = 2 ] && ui_print "Start script: could not be changed. The kernel is installed, but xxTR's old script still raises the CPU clocks at every start";
[ $done = 0 ] && ui_print "Start script: none of xxTR's found, nothing to clean";
ui_print "The phone now starts at stock clocks";

#
# Copyright (C) 2020 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#

# Inherit from those products. Most specific first.
$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base_telephony.mk)


# Inherit from atom device
$(call inherit-product, device/xiaomi/atom/device.mk)

# Inherit from common lineage configuration
$(call inherit-product, vendor/lineage/config/common_full_phone.mk)

EVO_BUILD_TYPE := UNOFFICIAL
TARGET_BUILD_APERTURE_CAMERA := false
TARGET_SUPPORTS_QUICK_TAP := true
TARGET_USES_MINI_GAPPS := true
PRODUCT_DEFAULT_DEV_CERTIFICATE := build/make/target/product/security/releasekey

# Device identifier. This must come after all inclusions.
# 诊断用：让 logd 把日志持久化到 /data/misc/logd，便于抓取早期启动日志
PRODUCT_PROPERTY_OVERRIDES += \
    persist.logd.logpersistd=logcatd \
    persist.logd.logpersistd.size=32

PRODUCT_NAME := lineage_atom
PRODUCT_DEVICE := atom
PRODUCT_BRAND := Redmi
PRODUCT_MODEL := M2004J7AC
PRODUCT_MANUFACTURER := Xiaomi
DEVICE_MAINTAINER := XJLe,Xayah,Raspberry-Monster,Laulan56

PRODUCT_GMS_CLIENTID_BASE := android-xiaomi

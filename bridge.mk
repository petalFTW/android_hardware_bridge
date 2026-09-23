# Bridge — system-wide crossfade engine (bridgefx) + controller.
# SPDX-License-Identifier: Apache-2.0

BRIDGE_PATH := hardware/bridge

PRODUCT_SOONG_NAMESPACES += $(BRIDGE_PATH)

PRODUCT_PACKAGES += \
    libbridgefx \
    BridgeController

# BridgeController is platform-signed + privileged; whitelist its
# signature|privileged permissions here.
PRODUCT_COPY_FILES += \
    $(BRIDGE_PATH)/controller/privapp-permissions-bridge.xml:$(TARGET_COPY_OUT_SYSTEM)/etc/permissions/privapp-permissions-bridge.xml

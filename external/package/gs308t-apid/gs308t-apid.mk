GS308T_APID_VERSION = local
GS308T_APID_SITE = $(BR2_EXTERNAL_GS308T_PATH)/../api
GS308T_APID_SITE_METHOD = local

define GS308T_APID_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) gs308t-apid MBEDTLS=/work/src/mbedtls O=rel CC="$(TARGET_CC)" CFLAGS="$(TARGET_CFLAGS) -Os" LDFLAGS="$(TARGET_LDFLAGS)"
endef
define GS308T_APID_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/gs308t-apid $(TARGET_DIR)/usr/sbin/gs308t-apid
endef
$(eval $(generic-package))

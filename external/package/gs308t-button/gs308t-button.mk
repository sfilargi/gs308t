GS308T_BUTTON_VERSION = local
GS308T_BUTTON_SITE = $(BR2_EXTERNAL_GS308T_PATH)/../button
GS308T_BUTTON_SITE_METHOD = local

define GS308T_BUTTON_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu11 -Wall -Wextra -Werror $(TARGET_LDFLAGS) -o $(@D)/gs308t-button $(@D)/gs308t-button.c
endef
define GS308T_BUTTON_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/gs308t-button $(TARGET_DIR)/usr/sbin/gs308t-button
endef
$(eval $(generic-package))

ifeq ($(J2ME_EMBEDDED),true)
J2ME_CPP := $(call my-dir)
include $(J2ME_CPP)/m3g/Android.mk
include $(J2ME_CPP)/micro3d/Android.mk
include $(J2ME_CPP)/mididriver/Android.mk
else
include $(filter-out %/mididriver/Android.mk,$(call all-subdir-makefiles))
endif

LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE    := GTASA_PCExperience
LOCAL_SRC_FILES := main.cpp \
                   include/mod/config.cpp \
                   include/mod/logger.cpp
LOCAL_C_INCLUDES := $(LOCAL_PATH)/include
LOCAL_LDLIBS    := -llog -ldl
include $(BUILD_SHARED_LIBRARY)

LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_CPP_EXTENSION := .cpp .cc
ifeq ($(TARGET_ARCH_ABI), armeabi-v7a)
    LOCAL_MODULE := Vloader
else
    LOCAL_MODULE := Vloader64
endif
# Engine only: no UI sources, no OpenGL/EGL linkage.
LOCAL_SRC_FILES := main.cpp mod/logger.cpp
LOCAL_CXXFLAGS += -O2 -DNDEBUG -std=c++17 -Wall -Wextra -Wno-unused-parameter
LOCAL_LDLIBS += -llog -lz
include $(BUILD_SHARED_LIBRARY)

# First native compile target: allocators + string pool only.
# These have the shallowest header graph (no Platform.h / GfxInternal.h).
set(TOD_CORE_SOURCES
    TOD1/AllocatorBase.cpp
    TOD1/BestFitAllocator.cpp
    TOD1/FirstFitSubAllocator.cpp
    TOD1/FrameBasedSubAllocator.cpp
    TOD1/PoolSubAllocator.cpp
    TOD1/SequentialSubAllocator.cpp
    TOD1/SingletonSubAllocator.cpp
    TOD1/StackBasedSubAllocator.cpp
    TOD1/SystemSubAllocator.cpp
    TOD1/StringsPool.cpp
)

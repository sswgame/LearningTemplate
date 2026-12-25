#include "pch.h"

#include "Core/Registry/ModuleObjectAutoRegister.h"

namespace sw
{
    namespace
    {
        /// @brief 이 스레드가 모듈 이미지를 올리는 구간의 중첩 깊이입니다(`ScopedModuleLibraryLoad`). 상수 초기화라 어느 이미지의 정적 초기화보다 먼저 선다.
        thread_local int32 t_imageLoadDepth = 0;
    } // namespace

    ScopedModuleLibraryLoad::ScopedModuleLibraryLoad()
    {
        ++t_imageLoadDepth;
    }

    ScopedModuleLibraryLoad::~ScopedModuleLibraryLoad()
    {
        --t_imageLoadDepth;
    }

    bool ScopedModuleLibraryLoad::isActive()
    {
        return t_imageLoadDepth > 0;
    }

    SW_DEFINE_REGISTRATION_CHAIN( ModuleObjectAutoRegister::getChain, ModuleObjectAutoRegister )

    ModuleObjectAutoRegister::ModuleObjectAutoRegister( ModuleObjectAttachTiming attachTiming ) noexcept
        : _pNext{ attachTiming == ModuleObjectAttachTiming::Deferred ? getChain().pushFront( this ) : nullptr }
    {
    }
} // namespace sw

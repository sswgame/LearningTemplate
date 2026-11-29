/**
 * @file Delegate.cpp
 * @brief 멀티캐스트 핸들 발급기입니다. 이 실체는 프로세스에 하나만 있어야 합니다.
 */
#include "pch.h"

#include "Core/Delegate/Delegate.h"

#include "Core/Container/IDAllocator.h"

namespace sw
{
    namespace
    {
        /** @brief 핸들 ID 공간입니다. 여러 스레드가 동시에 구독하므로 원자 판이고, 0 은 무효라 1 부터 나옵니다. */
        IDAllocator<uint64, IDPolicy::AtomicMonotonic> s_handleIDs{};
    } // namespace
} // namespace sw

namespace sw
{
    DelegateHandle DelegateHandle::allocate()
    {
        DelegateHandle handle{};
        handle._id = s_handleIDs.allocate();
        return handle;
    }
} // namespace sw

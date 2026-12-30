#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Character/Socket/SocketAnchorComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct SocketAnchorDevEntries @brief 소켓 앵커의 감시 값입니다. */
    REFLECT()
    struct SocketAnchorDevEntries final : DevEntryExtension<SocketAnchorDevEntries, SocketAnchorComponent>
    {
        REFLECT_BODY();

        /** @brief 부모 기준 높이입니다(m). 걸음새로 오르내리는 뼈를 따라가는지 시나리오가 본다. */
        FUNCTION( Watch = "SocketAnchor.Height", Tooltip = "Height of the socket anchor on target above its parent (m)" )
        float32 getHeight() const { return getTarget().getLocalPosition()._y; }
    };
} // namespace sw

#include "SocketAnchorDevEntries.cpp.gen.inl"

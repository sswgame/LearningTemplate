#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/Component/SceneLinkComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct SceneLinkDevEntries @brief 링크의 개발 명령입니다. */
    REFLECT()
    struct SceneLinkDevEntries final : DevEntryExtension<SceneLinkDevEntries, SceneLinkComponent>
    {
        REFLECT_BODY();

        FUNCTION( DevCommand = "link.preload", Tooltip = "on(bool): read the other side ahead of time, regardless of distance" )
        void setPreloadSignal( bool bOn ) { getTarget().setPreloadSignal( bOn ); }
    };
} // namespace sw

#include "SceneLinkDevEntries.cpp.gen.inl"

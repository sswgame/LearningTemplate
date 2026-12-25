/**
 * @file ZoneBehaviorOrigin.h
 * @brief 지역 볼륨의 모듈 한 줄이 어디서 왔는지(물려받음 · 바꿈 · 통째로 바꿈 · 더함 · 뺌)입니다 — 인스펙터 구역(`ZoneVolumeInspector`)이 글로 붙인다. ImGui 를 모릅니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneProfile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 모듈 줄 하나의 출처입니다. */
    ENUM()
    enum class ZoneBehaviorOrigin : uint8
    {
        Inherited ENUMERATOR( DisplayName = "inherited" ) = 0, ///< 프리셋 그대로
        Changed   ENUMERATOR( DisplayName = "changed here" ),  ///< 이 자리가 칸 몇 개를 바꿨다
        Replaced  ENUMERATOR( DisplayName = "replaced here" ), ///< 이 자리가 통째로 바꿨다
        Added     ENUMERATOR( DisplayName = "added here" ),    ///< 이 자리가 더했다
        Removed   ENUMERATOR( DisplayName = "removed here" )   ///< 이 자리가 뺐다
    };

    /** @brief 모듈 줄의 출처를 가르는 규칙입니다. */
    struct ZoneBehaviorOriginClassifier
    {
        /** @brief 덮어쓰기 @p pOverride(이 자리의 덮어쓰기에서 `VectorUtil::findBy<&ZoneBehaviorDef::_name>` 로 찾은 항목, 없으면 nullptr)와 프리셋에 그 모듈이 있는지로 출처를 정합니다. */
        static ZoneBehaviorOrigin classify( const ZoneBehaviorDef* pOverride, bool bInPreset )
        {
            if ( pOverride == nullptr )
                return ZoneBehaviorOrigin::Inherited;
            if ( bInPreset == false )
                return ZoneBehaviorOrigin::Added;
            switch ( pOverride->_op )
            {
                case ZoneOverrideOp::Merge:
                    return ZoneBehaviorOrigin::Changed;
                case ZoneOverrideOp::Replace:
                    return ZoneBehaviorOrigin::Replaced;
                case ZoneOverrideOp::Remove:
                    return ZoneBehaviorOrigin::Removed;
            }
            return ZoneBehaviorOrigin::Changed;
        }
    };
} // namespace sw::editor

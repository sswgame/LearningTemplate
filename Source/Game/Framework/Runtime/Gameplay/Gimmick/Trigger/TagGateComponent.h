/**
 * @file TagGateComponent.h
 * @brief 요구 태그를 모두 가진 것이 가까이 오면 열리는 문입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class TagGateComponent
     * @brief 막는 몸(콜라이더와 그래픽)을 가진 문입니다. `_requiredTags`(Ability.DoubleJump, Ability.Bomb)를 모두 가진 것이 `_openRadius` 안에 오면 몸을 끕니다.
     *        `_bStaysOpen` 이 켜져 있으면 한 번 열린 뒤 그대로 유지하고(진행 저장은 PROPERTY `_bOpen`), 아니면 떠날 때 닫힙니다. 2D 는 `_bPlanar` 로 Z 를 뺀 거리를 씁니다.
     */
    REFLECT( TickMode = Main, Category = "Gimmick", DisplayName = "Ability Gate", Tooltip = "Opens for objects carrying the required ability tags" )
    class SW_GAME_API TagGateComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit TagGateComponent( GameObject& owner );
        ~TagGateComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 몸의 켜짐은 상태에 싣지 않는다 — 되돌린 상태에서 다시 세웁니다. */
        void onStateApplied( bool bRestored ) override;
        bool isOpen() const { return _bOpen == SW_TRUE; }

    private:
        friend struct TagGateComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        void stepOnce();

    private:
        PROPERTY( Category = "Gate", DisplayName = "Required Tags", Tooltip = "Ability tags that open the gate" )
        TagContainer _requiredTags{};
        PROPERTY( Category = "Gate", DisplayName = "Open Radius", Min = 0.0, Units = m )
        float32 _openRadius{ 2.0f };
        PROPERTY( Category = "Gate", DisplayName = "Stays Open" )
        uint8 _bStaysOpen : 1;
        PROPERTY( Category = "Gate", DisplayName = "Planar", Tooltip = "2D distance (ignore Z)" )
        uint8 _bPlanar : 1;
        PROPERTY( RuntimeState, Category = "Gate", DisplayName = "Open", Tooltip = "Runtime / progress" )
        uint8 _bOpen : 1;

        PROPERTY( Transient )
        vector<GameObject*> _taggedList; ///< 스텝마다 태그 색인의 답을 받는 버퍼(용량 재사용, `TagIndex::findObjectsWithTags`)
    };
} // namespace sw

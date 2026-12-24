/**
 * @file SceneWorldMemberComponent.h
 * @brief 링크를 넘어 다른 세계에 선 오브젝트가 지금 든 세계입니다.
 * @details 세계(하위 레벨)에 저작한 오브젝트는 앵커의 자식이라 소속이 트리에서 나온다. 넘어간 몸은 앵커의 자식이 아니므로 `SceneLinkComponent::traverse` 가 이 컴포넌트에 적는다.
 *          컴포넌트 상태라 세이브 · 스냅숏에 실리고 몸과 함께 사라진다(언리얼 액터의 `ULevel` 소속 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SceneWorldMemberComponent
     * @brief 파일 머리말 참고.
     */
    REFLECT( Category = "Gameplay", DisplayName = "World Member", Tooltip = "World (sub-level) this object is in after crossing a link" )
    class SW_API SceneWorldMemberComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SceneWorldMemberComponent );

        explicit SceneWorldMemberComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~SceneWorldMemberComponent() override = default;

        /** @brief 든 세계(하위 레벨 이름)입니다. 비면 바탕 씬입니다. */
        const string& getWorldName() const { return _worldName; }
        void          setWorldName( string_view worldName ) { _worldName = string( worldName ); }

    private:
        friend class SceneLinkSubsystem; ///< 든 세계의 배속을 적는다

        PROPERTY( Category = "World", DisplayName = "World", Tooltip = "Sub-level name of the world the object is in (empty = base scene)" )
        string _worldName{};
        PROPERTY( Transient, ReadOnly )
        float32 _timeScale{ 1.0f }; ///< 지금 따르는 시계의 배속(세계 시계 기준, 감시용)
    };
} // namespace sw

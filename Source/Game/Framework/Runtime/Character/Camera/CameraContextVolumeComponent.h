/**
 * @file CameraContextVolumeComponent.h
 * @brief 카메라가 따라가는 오브젝트가 안에 있는 동안 카메라 상황(카탈로그 `<Context>` — 실내 · 좁은 길 · 보스 방)을 켜 두는 볼륨입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CameraDirectorComponent;
    class GameObjectManager;

    /**
     * @class CameraContextVolumeComponent
     * @brief 화면을 모는 디렉터(`CameraDirectorComponent::isViewDirector`)가 따라가는 오브젝트가 들어오면 그 디렉터의 상황 `_context` 를 켜고, 나가면 끕니다.
     * @details 시네머신 트리거 동작 · 언리얼 카메라 볼륨 자리다. 어느 프리셋으로 바꿀지는 카탈로그의 상황 표가 정하고 볼륨은 이름만 켠다.
     *          기준이 "로컬 플레이어의 폰" 이 아니라 "디렉터가 따라가는 것" 이라 분할 화면 · 관전 · 자동 플레이가 같은 규칙이다. 안에 선 채 따라가는 대상이 바뀌어도 맞춘다.
     *          같은 상황의 볼륨이 겹치면 마지막 볼륨을 나갈 때 끈다(방 둘을 잇는 문턱에서 깜박이지 않는다).
     *          보이는 것만 바꾸므로 월드마다 판정한다(`GameplayAuthority::Local`). 진입 동작은 바탕 볼륨과 같이 들어올 때마다 부른다.
     */
    REFLECT( TickMode = Main, Category = "Camera", DisplayName = "Camera Context Volume", Tooltip = "Keeps a camera context on while the object the view camera follows is inside" )
    class SW_GAME_API CameraContextVolumeComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CameraContextVolumeComponent );

        explicit CameraContextVolumeComponent( GameObject& owner );
        ~CameraContextVolumeComponent() override = default;

        /** @brief 켤 상황 이름을 정합니다. 코드로 만든 볼륨 · 테스트가 씁니다. 씬에 놓은 볼륨은 PROPERTY 가 채웁니다. */
        void setContext( const hashed_string& context ) { _context = context; }
        void onEndPlay() override;
        /** @brief 안에 무엇이 있거나 켠 디렉터가 있으면 틱 뒤에 디렉터를 맞춥니다. */
        void onTick( TickContext& context ) override;
        void onPropertyChanged( PropertyName propertyName ) override;

    protected:
        void onBodyEntered( const GameObject& other ) override;
        void onBodyExited( const GameObject& other ) override;
        /** @brief 꺼지면 안의 것을 내보낸 것이다(트리거 계약) — 켠 상황을 끕니다. */
        void onOwnerActiveInHierarchyChanged() override;

    private:
        /** @brief @p director 가 따라가는 것이 이 볼륨 안에 있는지입니다. 꺼진 볼륨에는 아무것도 없다. */
        [[nodiscard]] bool containsFollowed( const CameraDirectorComponent& director ) const;
        /** @brief 디렉터마다 안 · 밖이 바뀌었으면 상황을 켜거나 끕니다(틱 밖). */
        void refreshDirectors( GameObjectManager& manager );
        /** @brief 이 볼륨이 켠 상황을 모두 끕니다(틱 밖). */
        void releaseDirectors( const GameObjectManager& manager );
        /** @brief 같은 상황의 다른 볼륨이 붙들고 있지 않으면 @p director 의 상황을 끕니다. */
        void releaseContext( CameraDirectorComponent& director, const GameObjectManager& manager ) const;
        /** @brief 볼륨이 꺼졌으면 안의 것을 잊고, 켠 상황을 틱 밖에서 끕니다. */
        void releaseIfInactive();

    private:
        PROPERTY( Required, Category = "Camera", DisplayName = "Context", Tooltip = "Camera context name (<Context> of the preset catalog) kept on while the followed object is inside" )
        hashed_string _context{};
        PROPERTY( RuntimeState, Category = "Camera", DisplayName = "Occupants", Tooltip = "Bodies inside (runtime)" )
        vector<GameObjectHandle> _listOccupant{};
        PROPERTY( RuntimeState, Category = "Camera", DisplayName = "Directors", Tooltip = "Objects whose camera director this volume turned the context on for (runtime)" )
        vector<GameObjectHandle> _listDirector{};
    };
} // namespace sw

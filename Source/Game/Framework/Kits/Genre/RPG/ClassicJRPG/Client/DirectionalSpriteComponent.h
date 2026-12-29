/**
 * @file DirectionalSpriteComponent.h
 * @brief 3D 장면에 선 2D 스프라이트가 카메라에서 본 몸의 방향으로 클립을 고르고 카메라를 마주 보게 합니다(둠 · 옥토패스식 방향 스프라이트. Godot `AnimatedSprite3D` + 빌보드 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Movement/FacingDirection.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class DirectionalSpriteComponent
     * @brief 같은 오브젝트의 `SpriteAnimatorComponent` 에 `<클립>_<FacingDirection 이름>`(`walk_Down` · `idle_Left` …)을 틀고 `SpriteComponent` 의 요를 게임 카메라에 맞춥니다.
     * @details 구간 이름은 스프라이트 클립(`.sprite.xml`)이 기준이고 타일 걸음 뷰(`OverworldWalkerViewComponent`)와 같은 꼴이라 같은 클립을 쓴다. 클립에 없는 이름은 애니메이터가 알린다.
     *          방향 · 걷는 중이 같으면 다시 틀지 않아 걸음 동작이 끊기지 않는다. 틱 뒤 게임 스레드에서 카메라를 읽고 자기 오브젝트에만 쓴다.
     *          스프라이트는 오브젝트의 뿌리(또는 돌지 않은 부모 아래)여야 한다 — 로컬 요를 카메라의 월드 요로 둔다. 요만 돌리는 원통 빌보드라 발이 땅에서 뜨지 않는다.
     *          모습을 프레임마다 다시 놓는 쪽(`PrefabViewPool` — 회전을 덮는다)은 놓은 뒤에 `face` 를 부른다.
     */
    REFLECT( Category = "Rendering 2D", DisplayName = "Directional Sprite",
             Tooltip = "Picks the sprite clip for the body facing as seen from the game camera and turns the sprite to the camera; needs a Sprite and a Sprite Animator on the same object" )
    class SW_KIT_CLIENT_API DirectionalSpriteComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 카메라를 옮기는 쪽(디렉터 · 따라가는 카메라)이 돈 뒤에 읽는다
        static constexpr int32     kNoPlayingKey{ -1 };                ///< 아직 튼 애니메이션이 없다

        explicit DirectionalSpriteComponent( GameObject& owner );
        ~DirectionalSpriteComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /**
         * @brief 몸이 월드에서 보는 쪽 @p worldYaw(라디안, `OrientationUtil::computeYaw`)와 걷는 중인지를 정하고 바로 클립 · 빌보드를 맞춥니다. 게임 스레드, 틱 밖.
         * @param manager 이 오브젝트의 씬입니다(게임 카메라를 고른다).
         */
        void face( const GameObjectManager& manager, float32 worldYaw, bool bMoving );

    private:
        friend struct DirectionalSpriteComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 게임 카메라의 요로 스프라이트를 돌리고, 방향이나 걷는 중이 바뀌었으면 그 클립을 틉니다. 카메라 · 스프라이트가 없으면 아무 일도 하지 않습니다. */
        void apply( const GameObjectManager& manager );
        /**
         * @brief 카메라가 @p cameraYaw 쪽을 볼 때 @p facingYaw 쪽을 보는 몸이 화면에서 향하는 방향입니다.
         * @details 카메라를 마주 보면 `Down`, 등지면 `Up`, 화면 오른쪽을 보면 `Right` 다. 대각선은 좌우가 이긴다(`FacingDirectionInfo::fromOffset`).
         */
        static FacingDirection pickDirection( float32 facingYaw, float32 cameraYaw );

    private:
        PROPERTY( Required, Category = "Directional Sprite", DisplayName = "Idle Clip", Tooltip = "Clip name before the direction suffix while standing (idle plays idle_Down, idle_Left, idle_Right, idle_Up)" )
        string _idleClip{};
        PROPERTY( Required, Category = "Directional Sprite", DisplayName = "Move Clip", Tooltip = "Clip name before the direction suffix while moving (walk plays walk_Down, walk_Left, walk_Right, walk_Up)" )
        string _moveClip{};
        PROPERTY( RuntimeState, Units = rad )
        float32 _facingYaw{ 0.0f }; ///< 몸이 월드에서 보는 쪽. 틱 뒤에 적히고 다음 틱이 읽어 싣는다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bMoving{ SW_FALSE };
        PROPERTY( Transient )
        int32 _playingKey; ///< 마지막으로 튼 애니메이션의 `방향 * 2 + 걷는 중`(같으면 다시 틀지 않는다)
    };
} // namespace sw

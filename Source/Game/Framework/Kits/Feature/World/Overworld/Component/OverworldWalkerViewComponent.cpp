#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/Math.h"

#include "Engine/Animation/Component/SpriteAnimatorComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Feature/World/Overworld/Component/OverworldGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class OverworldWalkerViewComponent
     * @brief `TickGroup::PostUpdate` 에서 디렉터를 읽기만 하고 자기 오브젝트의 자리와 같은 오브젝트의 `SpriteAnimatorComponent` 에만 씁니다.
     * @details 애니메이션 이름은 `<idle|walk>_<down|left|right|up>` 이고, 스프라이트 클립(`.sprite.xml`)의 구간 이름이 그 기준이다 — 클립에 없는 이름은
     *          애니메이터가 알린다. 같은 이름이면 다시 틀지 않아(처음부터 다시 재생하지 않아) 칸을 이어 걸어도 걸음 동작이 끊기지 않는다.
     *          앞뒤 정렬은 깊이(Z)다: 직교 카메라의 투명 정렬(`engine/definitions/catalogs/engine.render2d.xml` 의 Auto = 시선 축)이 Z 가 큰 것을 먼저 그리므로,
     *          화면 위쪽(월드 Y 가 큰) 캐릭터가 뒤에 그려지도록 Z = 발 Y × `_depthPerUnitY` 로 둔다(유니티 Custom Axis (0, 1, 0) 와 같은 결과).
     */
    REFLECT( Category = "Overworld", DisplayName = "Overworld Walker View", Tooltip = "Follows the overworld game mode hero and picks the walk or idle animation for its facing" )
    class OverworldWalkerViewComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 디렉터(PrePhysics)가 이 프레임의 걸음을 끝낸 뒤에 읽는다.
        static constexpr int32     kNoPlayingKey{ -1 };                ///< 아직 튼 애니메이션이 없다

        explicit OverworldWalkerViewComponent( GameObject& owner );
        ~OverworldWalkerViewComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    private:
        PROPERTY( Category = "Walker", DisplayName = "Sprite Offset", Tooltip = "Sprite center from the feet (a 16x32 hero stands half a tile above its tile center)", Units = m, Meta = "Shape=None" )
        float2 _spriteOffset{ 0.0f, 0.0f };
        PROPERTY( Category = "Walker", DisplayName = "Depth Per Unit Y", Tooltip = "Z per world unit of feet Y; positive draws higher characters behind lower ones" )
        float32 _depthPerUnitY{ 0.01f };

        PROPERTY( NoSave )
        int32 _playingKey; ///< 마지막으로 튼 애니메이션의 `방향 * 2 + 걷는 중`(같으면 다시 틀지 않는다). `kNoPlayingKey` 면 아직 튼 것이 없다

        PROPERTY( NoSave )
        SceneTransformSlotRef _transform; ///< 자기 루트
    };

    OverworldWalkerViewComponent::OverworldWalkerViewComponent( GameObject& owner )
        : GameComponent{ owner }
        , _playingKey{ kNoPlayingKey }
        , _transform{}
    {
    }

    void OverworldWalkerViewComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _playingKey = kNoPlayingKey;
    }

    void OverworldWalkerViewComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        GameObject& owner = getOwner();
        if ( _transform.isTargetAlive() == false && _transform.tryLink( findOwnerScene() ) == false )
            return;
        const OverworldGameModeComponent* pGameMode = findGameMode<OverworldGameModeComponent>();
        if ( pGameMode == nullptr || pGameMode->isStarted() == false )
            return;
        const float3& feet = pGameMode->getHeroPosition();
        _transform.setLocalPosition( float3{ feet._x + _spriteOffset._x, feet._y + _spriteOffset._y, feet._y * _depthPerUnitY } );

        SpriteAnimatorComponent* pAnimator = owner.getComponent<SpriteAnimatorComponent>();
        if ( pAnimator == nullptr )
            return;
        // 걷는 중 · 방향이 같으면 프레임마다 이름을 짓고 비교하지 않는다.
        const bool            bWalking   = pGameMode->isHeroWalking();
        const FacingDirection facing     = pGameMode->getHeroFacing();
        const int32           playingKey = FacingDirectionInfo::makeAnimationKey( facing, bWalking );
        if ( playingKey == _playingKey )
            return;
        // 애니메이션 이름은 줄기 `walk` · `idle` 에 방향 꼬리를 붙인 것이다(`walk_Down` — `FacingDirectionInfo::appendAnimationSuffix`).
        string animation = bWalking ? "walk" : "idle";
        FacingDirectionInfo::appendAnimationSuffix( animation, facing );
        pAnimator->play( animation );
        _playingKey = playingKey;
    }
} // namespace sw

#include "OverworldWalkerViewComponent.cpp.gen.inl"

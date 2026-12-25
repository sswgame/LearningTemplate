#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Color.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPoolSet.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Component/AdventureGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Samples/Hub/Velmora/VelmoraHeroGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class VelmoraHeroViewComponent
     * @brief 영웅 입력을 명령으로 넘기고 동행 · 회수 무기 · 수집품 · 듣기 표식 · 분사 높이를 그리며, 카메라를 플레이어에 두고 처형 때 끊김 없이 다가갑니다.
     */
    REFLECT( Category = "Velmora", DisplayName = "Velmora Hero View",
             Tooltip = "Client side of the Velmora hero: input, companion, thrown weapon, collectibles, listen markers and the one-take camera" )
    class VelmoraHeroViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit VelmoraHeroViewComponent( GameObject& owner );
        ~VelmoraHeroViewComponent() override;

    protected:
        void destroyViews( GameObjectManager& manager ) override;

    private:
        // 그림 크기 · 높이(m). 판정과 무관한 임시 공 그림이다.
        static constexpr float32 kCompanionSize = 0.45f;
        static constexpr float32 kWeaponSize    = 0.3f;
        static constexpr float32 kItemSize      = 0.3f;
        static constexpr float32 kBenchSize     = 0.8f;
        static constexpr float32 kLeverSize     = 0.35f;
        static constexpr float32 kHeardSize     = 0.35f;
        static constexpr float32 kHeardHeight   = 1.6f;
        static constexpr float32 kBodyHeight    = 0.5f;
        static constexpr float32 kBenchWeapon   = 1.0f;
        static constexpr float32 kSpinPerFrame  = 0.1f;

        // 임시 공 그림의 색. 서로 구별만 되면 된다.
        static constexpr SRGBColor kCompanionColor{ 0.30f, 0.75f, 0.45f };
        static constexpr SRGBColor kBenchColor{ 0.55f, 0.38f, 0.22f };
        static constexpr SRGBColor kLeverColor{ 0.60f, 0.60f, 0.65f };
        static constexpr SRGBColor kItemColor{ 1.00f, 0.82f, 0.25f };
        static constexpr SRGBColor kHeardColor{ 0.40f, 0.90f, 1.00f };
        static constexpr SRGBColor kHoverColor{ 1.00f, 0.55f, 0.15f };
        static constexpr SRGBColor kWeaponColor{ 0.85f, 0.20f, 0.20f };

        void updateView( GameObjectManager& manager, VelmoraHeroGameModeComponent& hero );
        void submitInput( const GameModeInput& input, VelmoraHeroGameModeComponent& hero );
        void showHero( const VelmoraHeroGameModeComponent& hero, GameObjectManager& manager );
        void updateCamera( const VelmoraHeroGameModeComponent& hero, GameObjectManager& manager );
        void showBall( GameObjectManager& manager, const float2& position, float32 height, float32 size, const SRGBColor& color );

    private:
        PROPERTY( Required, Category = "Input", DisplayName = "Throw Action" )
        hashed_string _throwAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Rage Action" )
        hashed_string _rageAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Finish Action" )
        hashed_string _finishAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Assist Action" )
        hashed_string _assistAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Swap Gadget Action" )
        hashed_string _swapGadgetAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Gadget Action" )
        hashed_string _gadgetAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Gadget Hold Action" )
        hashed_string _gadgetHoldAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Craft Action" )
        hashed_string _craftAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Listen Action" )
        hashed_string _listenAction{};
        PROPERTY( Category = "View", DisplayName = "Sphere Prefab", Required )
        AssetRef<PrefabAsset> _spherePrefab{};
        PROPERTY( Category = "Camera", DisplayName = "Camera Object", Tooltip = "Object with the Camera Director that follows the player" )
        hashed_string _cameraName{};
        PROPERTY( Category = "Camera", DisplayName = "Follow Preset" )
        hashed_string _followPreset{};
        PROPERTY( Category = "Camera", DisplayName = "Finisher Preset" )
        hashed_string _finisherPreset{};

        PROPERTY( Transient )
        PrefabViewPoolSet _sphereViews;
        PROPERTY( Transient )
        float32 _spin{ 0.0f };
        PROPERTY( Transient )
        uint8 _bFinisherShown : 1;
    };

    VelmoraHeroViewComponent::VelmoraHeroViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&VelmoraHeroViewComponent::updateView, &VelmoraHeroViewComponent::submitInput>() )
        , _sphereViews{}
        , _bFinisherShown{ SW_FALSE }
    {
    }

    VelmoraHeroViewComponent::~VelmoraHeroViewComponent() = default;

    void VelmoraHeroViewComponent::destroyViews( GameObjectManager& manager )
    {
        _sphereViews.destroyAll( manager );
        _bFinisherShown = SW_FALSE;
    }

    void VelmoraHeroViewComponent::updateView( GameObjectManager& manager, VelmoraHeroGameModeComponent& hero )
    {
        dispatchInput( manager, hero );
        updateCamera( hero, manager );
        drawFrame( std::tie( _sphereViews ), manager, &VelmoraHeroViewComponent::showHero, hero, manager );
    }

    void VelmoraHeroViewComponent::submitInput( const GameModeInput& input, VelmoraHeroGameModeComponent& hero )
    {
        VelmoraHeroCommand command;
        command._bThrow      = input.wasActionTriggered( _throwAction );
        command._bRage       = input.wasActionTriggered( _rageAction );
        command._bFinish     = input.wasActionTriggered( _finishAction );
        command._bAssist     = input.wasActionTriggered( _assistAction );
        command._bSwapGadget = input.wasActionTriggered( _swapGadgetAction );
        command._bGadget     = input.wasActionTriggered( _gadgetAction );
        command._bCraft      = input.wasActionTriggered( _craftAction );
        command._bGadgetHeld = input.isActionDown( _gadgetHoldAction );
        command._bListenHeld = input.isActionDown( _listenAction );
        (void)hero.submitHeroInput( command ); // 열린 판인지는 위에서 보았다
    }

    void VelmoraHeroViewComponent::updateCamera( const VelmoraHeroGameModeComponent& hero, GameObjectManager& manager )
    {
        GameObject* const                       pCamera    = manager.findGameObjectByName( _cameraName );
        CameraDirectorComponent* const          pDirector  = pCamera != nullptr ? pCamera->getComponent<CameraDirectorComponent>() : nullptr;
        const AdventureGameModeComponent* const pAdventure = getOwner().getComponent<AdventureGameModeComponent>();
        GameObjectHandle                        focusObject{};
        float3                                  focus{};
        const bool                              bBound = pDirector != nullptr && pAdventure != nullptr;
        if ( bBound == false || pAdventure->tryGetCameraFocus( focusObject, focus ) == false )
            return;
        pDirector->setFocusPoint( focus );
        const bool bFinisher = hero.isFinisherShot();
        if ( bFinisher == ( _bFinisherShown == SW_TRUE ) )
            return;
        // 전환은 디렉터의 원테이크 블렌드(`_oneTakeBlend`)라 컷이 나지 않는다.
        if ( pDirector->activatePreset( bFinisher ? _finisherPreset : _followPreset ) )
            _bFinisherShown = bFinisher ? SW_TRUE : SW_FALSE;
    }

    void VelmoraHeroViewComponent::showBall( GameObjectManager& manager, const float2& position, float32 height, float32 size, const SRGBColor& color )
    {
        (void)_sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( position, height ), float3{ size }, 0.0f, color );
    }

    void VelmoraHeroViewComponent::showHero( const VelmoraHeroGameModeComponent& hero, GameObjectManager& manager )
    {
        const AdventureGameModeComponent* const pAdventure = getOwner().getComponent<AdventureGameModeComponent>();
        if ( pAdventure == nullptr )
            return;
        const float2 player = pAdventure->getPlayerPosition();
        showBall( manager, hero.getCompanionPosition(), kBodyHeight, kCompanionSize, kCompanionColor );
        showBall( manager, hero.getWorkbenchPosition(), kBodyHeight, kBenchSize, kBenchColor );
        showBall( manager, hero.getLeverPosition(), kBodyHeight, kLeverSize, kLeverColor );
        for ( const VelmoraCollectibleDef& item : hero.getCollectibleDefs() )
        {
            if ( hero.getCollected().contains( item._id ) == false )
                showBall( manager, item._position, kBodyHeight, kItemSize, kItemColor );
        }
        for ( const float2& heard : hero.getHeardPositions() )
        {
            showBall( manager, heard, kHeardHeight, kHeardSize, kHeardColor );
        }
        if ( hero.getHeight() > 0.0f )
            showBall( manager, player, kBodyHeight + hero.getHeight(), kCompanionSize, kHoverColor );

        if ( hero.isUpgrading() )
        {
            // 손질: 작업대 위에서 무기를 돌려 가며 만진다
            _spin += kSpinPerFrame;
            (void)_sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( hero.getWorkbenchPosition(), kBenchWeapon ), float3{ kWeaponSize * 2.0f, kWeaponSize * 0.5f, kWeaponSize }, _spin,
                                     kWeaponColor );
        }
        else if ( hero.getWeapon().getPhase() != ReturningWeaponPhase::Held )
        {
            const float3& weapon = hero.getWeapon().getPosition();
            showBall( manager, float2{ weapon._x, weapon._z }, weapon._y, kWeaponSize, kWeaponColor );
        }
    }
} // namespace sw

#include "VelmoraHeroViewComponent.cpp.gen.inl"

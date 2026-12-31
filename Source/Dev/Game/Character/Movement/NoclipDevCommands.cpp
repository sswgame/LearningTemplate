/**
 * @file NoclipDevCommands.cpp
 * @brief `cheat.noclip [on|off]` — 플레이어가 모는 캐릭터를 벽을 지나 날게 합니다(언리얼 `Ghost` · `Walk` 자리). 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 디버그 카메라 비행과 달리 폰이 움직인다 — 스트리밍 · 트리거 · 카메라가 폰을 따라온다.
 *          shortcut: `CharacterMovementComponent` 로 걷는 폰만 난다. 제 이동기를 가진 폰(슈터 · 탈것 · 2D)이 필요해지면 그 이동기의 멈춤(`suspend`)을 인터페이스로 묶는다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/VectorMath.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class NoclipFlightComponent
     * @brief 붙어 있는 동안 캐릭터 컨트롤러를 물리에서 빼고(`CharacterControllerComponent::suspend`) 폰의 의도대로 오브젝트를 옮깁니다. 떼면 그 자리에서 다시 걷습니다.
     * @details 명령이 붙이고 뗀다(저장하지 않는 파생 컴포넌트). 속도는 그 캐릭터의 달리기 속도다.
     */
    REFLECT()
    class NoclipFlightComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit NoclipFlightComponent( GameObject& owner );
        ~NoclipFlightComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    private:
        Subscription _bodySuspension; ///< 나는 동안 쥐는 캐릭터 컨트롤러 멈춤
    };

    NoclipFlightComponent::NoclipFlightComponent( GameObject& owner )
        : Component{ owner }
        , _bodySuspension{}
    {
    }

    void NoclipFlightComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        CharacterControllerComponent* const pController = getOwner().getComponent<CharacterControllerComponent>();
        if ( pController != nullptr )
            _bodySuspension = pController->suspend();
    }

    void NoclipFlightComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const              pPawn       = getOwner().getComponent<PawnComponent>();
        const CharacterMovementComponent* const pMovement   = getOwner().getComponent<CharacterMovementComponent>();
        CharacterControllerComponent* const     pController = getOwner().getComponent<CharacterControllerComponent>();
        const bool                              bNoBody     = pMovement == nullptr || pController == nullptr;
        if ( pPawn == nullptr || bNoBody )
            return;
        const ControlIntent& intent    = pPawn->getIntent();
        const float3         direction = OrientationUtil::computeLookDirection( intent._controlYaw, intent._controlPitch ) * intent._move._y + OrientationUtil::computeRight( intent._controlYaw ) * intent._move._x +
                                         float3{ 0.0f, intent._moveUp, 0.0f };
        pController->setWorldPosition( pController->getWorldPosition() + direction * ( pMovement->getSprintSpeed() * context.getDeltaTime().count() ) );
    }

    namespace
    {
        struct NoclipDevCommandsInternal
        {
            /** @brief 인자가 없으면 폰마다 뒤집습니다. 넷 걸음이 움직이는 몸은 서버의 자리로 되돌려지므로 세지 않고 까닭을 답한다. */
            static DevCommandResult runNoclip( const vector<string>& listArgument )
            {
                bool bArgumentOn{ false };
                if ( DevCommandRegistrySubsystem::readOptionalBoolArgument( listArgument, 0, bArgumentOn ) == false )
                    return DevCommandFailure::invalidArguments();
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                uint32 characterCount = 0;
                uint32 flyingCount    = 0;
                for ( const PawnComponent* const pPawn : pManager->getComponentRegistry().getAll<PawnComponent>() )
                {
                    if ( ControlSystem::isLocallyControlled( *pManager, *pPawn ) == false )
                        continue;
                    GameObject&                             owner     = pPawn->getOwner();
                    const CharacterMovementComponent* const pMovement = owner.getComponent<CharacterMovementComponent>();
                    if ( pMovement == nullptr || owner.getComponent<CharacterControllerComponent>() == nullptr )
                        continue;
                    if ( pMovement->isNetDriven() )
                        return DevCommandFailure::makeFormat( "cheat.noclip: the net session moves '%#' - the server would pull it back", owner.getName().c_str() );
                    NoclipFlightComponent* const pFlight = owner.getComponent<NoclipFlightComponent>();
                    const bool                   bOn     = listArgument.empty() ? pFlight == nullptr : bArgumentOn;
                    ++characterCount;
                    flyingCount += bOn ? 1u : 0u;
                    if ( bOn && pFlight == nullptr )
                        owner.addComponent<NoclipFlightComponent>()->setTransient( true ); // 명령은 틱 밖에서 돌아 바로 붙는다
                    else if ( bOn == false && pFlight != nullptr )
                        (void)owner.removeComponent( pFlight ); // 방금 이 오브젝트에서 찾은 것이다
                }
                if ( characterCount == 0 )
                    return DevCommandFailure::make( "cheat.noclip: no locally controlled character in the active scene" );
                return DevCommandReply::okFormat( "cheat.noclip flying %# of %# character(s)", flyingCount, characterCount );
            }
        };
    } // namespace

    SW_DEV_COMMAND( CheatNoclip, "cheat.noclip", "cheat.noclip [on|off]", "Toggle flying through walls on every locally controlled character (move keys follow the view)",
                    &NoclipDevCommandsInternal::runNoclip );
} // namespace sw

#include "NoclipDevCommands.cpp.gen.inl"

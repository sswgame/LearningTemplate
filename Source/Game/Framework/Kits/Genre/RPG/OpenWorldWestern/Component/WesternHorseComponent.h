/**
 * @file WesternHorseComponent.h
 * @brief 말 한 마리의 상태(`WesternHorse` — 스태미나 · 유대 · 겁)를 가지고 탈것 이동에 잇습니다. 질주는 스태미나(`WesternHorse::gallop`)가 버틸 때만 하고, 유대 능력이 없으면
 *        질주할 수 없으며, 타는 동안 유대가 쌓이고, 겁이 나서 탄 사람을 떨어뜨리면 강제로 하차합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternHorse.h"
#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class VehicleSeatComponent;
    struct WesternHorseDef;
    class Archive;

    /**
     * @class WesternHorseComponent
     * @brief 말 오브젝트(폰, `MountMovementComponent`, 좌석)에 붙습니다. 품종(`_breed`)은 디렉터(`WesternGameModeComponent`)가 연 서부극 카탈로그의 `<Horse id>` 입니다.
     * @details 첫 틱에 디렉터(`getGameMode`)의 카탈로그로 말을 연다. 디렉터가 판을 열지 못했거나 품종이 카탈로그에 없으면 오류를 한 번 남기고 서지 않는다(기본 품종으로 바꾸지 않는다).
     *          PostUpdate 틱 하나가 탈것을 몬 뒤(`ride`) 시간을 흘린다. 걸음새는 PrePhysics 의 탈것 이동이 이번 프레임에 이미 골랐으므로 그 질주로 스태미나를 쓰고,
     *          바닥나면 질주를 막았다가 `_resumeGallopRatio` 만큼 돌아오면 푼다(막기 · 풀기는 다음 프레임의 걸음새 고르기가 읽는다). 게임 시간은 디렉터가 월드 시계에서 읽어 넘긴다(`addGameHours`).
     *          겁은 `frighten` 으로 주며, 반응이 `Bucked` 면 앉은 이를 모두 강제로 내린다(결정 9: 탑승 중 쓰러지거나 말이 떨어뜨리면 강제 하차).
     *          상태는 스냅숏에 싣는다(`writeState` · `readState`, 이 .cpp 가 `StatefulComponentAutoRegister` 로 모든 게임의 스냅샷에 올린다). 복원 바이트는 말을 연 뒤에 적용한다.
     */
    REFLECT( Category = "Western", DisplayName = "Western Horse", Tooltip = "Owns one WesternHorse (stamina, bond, fear), ties it to mount movement (gallop on stamina, bond abilities, buck the rider off) and runs its time" )
    class SW_KIT_API WesternHorseComponent : public GameComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( WesternHorseComponent ); ///< 행동 자리의 총소리가 곁의 말을 찾는다(`WesternGameModeComponent::frightenHorses`)

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 걸음새는 PrePhysics 의 탈것 이동이 고른다. 그 뒤에 질주로 스태미나를 쓰고 회복 · 코어 감소를 흘린다.

        static constexpr StateFormatDesc kStateFormat{ "WWHS" };

        explicit WesternHorseComponent( GameObject& owner );
        ~WesternHorseComponent() override;

        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 말 상태를 씁니다. 첫 값은 표와 버전이고, 말을 열었는지와 (열었으면) 말 상태가 뒤따릅니다. */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );
        /** @brief 말을 열기 전에 받은 상태는 `_restore` 가 들고 있다가 말을 연 뒤 연다. 읽지 못하면 새 말로 간다. */
        SW_DEFERRED_STATE_RESTORE( _restore );

        /** @brief 말을 열었으면 그 상태이고, 아니면 nullptr 입니다(HUD · 감시 값이 읽는다). */
        const WesternHorse* findHorse() const { return _horse.findValue(); }
        FUNCTION( Watch = "Western.Stamina", Tooltip = "Stamina ratio (0..1) of the western horse on target" )
        optional<float32> findStaminaRatio() const
        {
            return _horse.transform( []( const WesternHorse& horse )
            { return horse.getStamina().getRatio(); } );
        }
        FUNCTION( Watch = "Western.HorseFear", Tooltip = "Fear (0..1, 1 spooks it) of the western horse on target" )
        optional<float32> findFear() const { return _horse.transform( &WesternHorse::getFear ); }
        FUNCTION( Watch = "Western.HorseBond", Tooltip = "Bond experience of the western horse on target" )
        optional<float32> findBondExperience() const { return _horse.transform( &WesternHorse::getBondExperience ); }
        /**
         * @brief 곁에서 돌봅니다. 같은 오브젝트 `RaisingComponent` 의 활동을 적힌 차례로 훑어, 말에게 지금 되는 첫 활동 하나를 합니다. 디렉터의 돌봄 버튼이 부른다.
         * @return 한 활동 id. 할 것이 없거나 말을 열지 않았으면 빈 id 입니다.
         */
        hashed_string care( const hashed_string& foodID );
        FUNCTION( Watch = "Western.HorseGeneration", Tooltip = "Generation grade of the western horse on target" )
        optional<int32> findGeneration() const { return _horse.transform( &WesternHorse::getGeneration ); }
        FUNCTION( Watch = "Western.HorseBreedCount", Tooltip = "Times the western horse on target was used as a breeding partner" )
        optional<int32> findBreedCount() const { return _horse.transform( &WesternHorse::getBreedCount ); }
        /** @brief 개발 명령 `western.bond <object> <xp>` — 말의 유대 경험치를 더합니다. */
        FUNCTION( DevCommand = "western.bond", Tooltip = "Add bond experience to the horse" )
        bool grantBond( int32 experience );
        /** @brief 개발 명령 `western.frighten <object> <amount>` — 곁의 총소리처럼 겁을 줍니다(`frighten`). 말을 열지 않았거나 양이 0 이하면 false 입니다. */
        FUNCTION( DevCommand = "western.frighten", Tooltip = "Frighten the horse like a gunshot nearby" )
        bool scare( float32 amount );
        /** @brief @p partner 와 교배해 이 말이 새끼가 됩니다(`WesternHorse::breed`). 두 말이 열려 있지 않으면 false 입니다. */
        [[nodiscard]] bool breedWith( WesternHorseComponent& partner );
        /** @brief 겁을 줍니다(총소리, 뱀). 반응이 `Bucked` 면 앉은 이를 모두 강제로 내리며, 틱 안이면 틱 뒤에 내립니다. 말을 열지 않았으면 `Calm` 입니다. */
        WesternHorseReaction frighten( float32 amount );
        /** @brief 총상을 입힙니다(`WesternHorse::takeDamage`). 쓰러져 `Bucked` 면 앉은 이를 모두 강제로 내리며, 틱 안이면 틱 뒤에 내립니다. 말을 열지 않았으면 `Calm` 입니다. */
        WesternHorseReaction applyDamage( float32 amount );
        /**
         * @brief 월드 시계가 흐른 게임 시간(시)을 넘깁니다. 다음 틱이 먹이 코어 · 솔질 대기에 쓴다(여러 번이면 더한다).
         * @details 말이 제 시계를 따로 두면 `AdvanceGameTime` · 데드아이 느려짐 · 잠 같은 시계의 모든 흐름이 말에 닿지 않아 말만 다른 시간을 산다.
         */
        void addGameHours( float32 gameHours ) { _pendingGameHours += gameHours; }

    private:
        /** @brief 디렉터의 카탈로그로 말을 엽니다. 열지 못하면 까닭을 오류로 남기고 false 입니다. */
        [[nodiscard]] bool initializeHorse();
        /** @brief 같은 오브젝트의 탈것 이동에 탄 사람 · 걸음새 상한 · 질주 허용을 맞추고 이번 프레임 질주로 스태미나를 씁니다. 탈것 이동이 없으면 아무것도 하지 않는다. */
        void ride( WesternHorse& horse, float32 deltaTime );
        /** @brief 이 말의 좌석에 앉은 이를 모두 강제로 내립니다. 접속한 클라이언트의 월드에서는 내리지 않습니다. */
        FUNCTION( TestCallable )
        void throwRiders();
        /** @brief @p reaction 이 `Bucked` 면 앉은 이를 틱 뒤에 내리고, 반응을 그대로 돌려줍니다(`frighten` · `applyDamage` 가 같은 길을 쓴다). */
        WesternHorseReaction throwRidersOnBucked( WesternHorseReaction reaction );
        /** @brief 운전석에 누가 앉아 있는지 반환합니다. 찾은 운전석은 `_driverSeat` 에 담아 둡니다. */
        bool pollRidden();

    private:
        PROPERTY( Category = "Horse", DisplayName = "Breed", Tooltip = "<Horse id> in the western catalog" )
        CatalogKey<WesternHorseDef> _breed{};
        PROPERTY( Category = "Horse", DisplayName = "Seed", Min = 0, Tooltip = "Random seed for fear reactions" )
        int32 _seed{ 1 };
        PROPERTY( Category = "Horse", DisplayName = "Gallop Ability", Tooltip = "Bond ability the horse needs before it can gallop (empty: any horse gallops)" )
        hashed_string _gallopAbility{};
        PROPERTY( Category = "Horse", DisplayName = "Resume Gallop Ratio", Min = 0.0, Max = 1.0, Tooltip = "Stamina ratio at which a horse that ran out may gallop again" )
        float32 _resumeGallopRatio{ 0.25f };

        PROPERTY( CustomSave )
        optional<WesternHorse> _horse; ///< 말을 열었으면 값이 있다
        PROPERTY( CustomSave )
        DeferredStateRestore _restore; ///< 말을 열기 전에 받은 상태
        PROPERTY( NoSave )
        TComponentHandle<VehicleSeatComponent> _driverSeat{}; ///< 찾아 둔 운전석(`pollRidden` 이 등록부 훑기를 매 틱 하지 않는다)
        PROPERTY( NoSave )
        float32 _pendingGameHours{ 0.0f }; ///< 디렉터가 넘긴 게임 시간(`addGameHours`)으로 다음 틱이 쓴다
        PROPERTY( NoSave )
        uint8                  _bFailed  : 1; ///< 열지 못했다(오류를 남겼다 — 다시 시도하지 않는다)
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw

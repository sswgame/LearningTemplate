/**
 * @file ArenaUnitComponent.h
 * @brief 아레나 유닛 하나의 폰 쪽 — 의도(`ControlIntent`)로 움직이고 어빌리티 입력 번호를 누릅니다. 조종자(플레이어 · AI)는 따로 산다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/ArenaUnitSnapshot.h"
#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Ability;
    class AbilitySystemComponent;
    class ArenaGameModeComponent;
    class GameObjectHandle;
    class GameObjectManager;
    class PartyComponent;
    class PawnComponent;
    class ProjectileCatalog;
    struct AreaShape;

    /** @brief 폰 버튼 하나가 누르는 어빌리티 입력 번호입니다(유닛 프리팹의 데이터 — 번호는 *.abilities.xml 의 세트가 어빌리티에 준 `input` 이다). */
    REFLECT()
    struct ArenaAbilityButton
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Pawn button name (the pawn schema's button)" )
        hashed_string _button{};
        PROPERTY( Required, Min = 1, Tooltip = "Ability input id the button presses (*.abilities.xml)" )
        int32 _inputID{ 0 };
        PROPERTY( Tooltip = "Show the ability's range on the ground while the button is held and cast on release" )
        bool _bAimOnHold{ false };
    };

    /**
     * @class ArenaUnitComponent
     * @brief 유닛 오브젝트(메시 · 어빌리티 시스템 · HP 바 · 폰과 같은 오브젝트)에 붙어 그 유닛만 움직입니다. 의도만 읽습니다 — 입력 맵도, 판단도 없다.
     * @details 기본 틱 그룹(`DuringPhysics`)에서 돕니다 — 디렉터(`PrePhysics`)가 이번 프레임의 유닛 모습을 다 적은 뒤이고, 의도는 조종 시스템이 틱 전에 채웠다.
     *          한 틱의 차례: (1) 바라보는 쪽 — `_facingMode` 가 `MoveDirection` 이면 움직이는 쪽, `ControlYaw` 면 조종 요(AI 가 초점으로 돌린다)
     *          (2) 폰 버튼(`_listAbilityButton`, 프리팹 데이터)의 발동 · 해제를 어빌리티 입력 번호로 바꿔 같은 오브젝트의 어빌리티 시스템과 같은 워커라 그 자리에서 발동한다
     *          `_bAimOnHold` 버튼은 누르는 동안 `AreaIndicatorComponent` 로 범위를 보이고 떼면 발동합니다(로스트아크 · 리그 오브 레전드의 조준 후 시전).
     *          (3) 이동 —이동 속도는 `MoveSpeed` current, 대시 중(`State.Dashing`)에는 의도와 상관없이 바라보는 쪽으로 (4) 적끼리 겹치지 않게 밀기 (5) 아레나 안으로.
     *          자기 오브젝트에만 씁니다. 디렉터는 핸들로 들고 매 프레임 풉니다. 어빌리티가 디렉터를 찾는 길도 이 핸들입니다(`ArenaGameModeComponent::findForUnit`).
     */
    REFLECT( Category = "AbilityArena", DisplayName = "Arena Unit", Tooltip = "Pawn side of an arena unit: moves and presses ability inputs from the control intent" )
    class SW_KIT_API ArenaUnitComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 몸 상태 칸을 코덱 상태 바이트로 싣습니다(`io.reflected`). 유닛은 씬 섹션에 없어 디렉터가 이 바이트로 다시 세운 몸에 입힌다. */
        static constexpr bool kStateBytesRoot = true;

        explicit ArenaUnitComponent( GameObject& owner );
        ~ArenaUnitComponent() override = default;

        /** @brief 폰 버튼 이름의 인덱스를 다시 찾게 합니다(폰 스키마는 시작 전에 정해진다). */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 풀 반환: 쓰러짐 시계 · 지난 버튼을 비웁니다. 디렉터 · 바라보는 쪽은 `linkGameMode` 가 정합니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /** @brief 대시 중(`State.Dashing` 태그)인지입니다. 유닛의 이동과 자동 전투 AI 의 감각이 같은 판정을 쓴다. */
        [[nodiscard]] static bool isDashing( const AbilitySystemComponent& abilitySystem );

        /** @brief 따를 디렉터와 처음 바라볼 쪽을 정합니다(디렉터가 스폰한 뒤 부른다). */
        void initializeUnit( GameObjectHandle gameMode, const float3& facing );
        /** @brief 바라보는 방향(XZ 평면의 단위 벡터)입니다. 어빌리티가 투사체 방향으로 쓴다(같은 오브젝트의 워커에서). */
        const float3& getFacing() const { return _facing; }
        /** @brief 쓰러진 뒤 걷기까지 남은 비율입니다. 서 있으면 1, 걷을 때 0 입니다. 쓰러짐 연출(`ArenaSquashOnDeathComponent`)이 같은 오브젝트의 틱에서 읽습니다. */
        float32 getDeathRemainRatio() const { return _deathRemainRatio; }

        /**
         * @brief 다음 틱이 읽는 몸 상태(바라보는 쪽 · 쓰러짐 비율 · 지난 버튼)를 싣습니다. 상태 코덱이 부른다(`ComponentStateCodec::captureObject`).
         * @details 유닛은 디렉터가 세우는 파생 오브젝트라 씬 섹션에 없다. 디렉터가 유닛 기록에 이 오브젝트의 코덱 바이트를 실어 다시 세운 몸에 입힌다.
         */
        SW_DECLARE_STATE_IO_OR_REVERT();

    private:
        friend struct ArenaUnitComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 플레이어의 편성(디렉터의 플레이어 상태 오브젝트)입니다. 없으면 nullptr 입니다. 틱 뒤에 부른다. */
        PartyComponent* findParty( GameObjectManager& manager ) const;
        /** @brief 명령 · 보내기가 따를 일원을 다음 것(모두 → 나와 있는 일원 차례 → 모두)으로 바꿉니다. 틱 뒤에 부른다. */
        void selectNextMember( const PartyComponent& party );
        /** @brief 폰 버튼의 발동 · 뗌을 어빌리티 입력 번호의 눌림 · 뗌으로 넘깁니다. */
        void pressAbilityButtons( const PawnComponent& pawn, AbilitySystemComponent& abilitySystem );
        /** @brief `_aimingInputID` 에 맞춰 같은 오브젝트의 범위 표시를 켜거나 끕니다. 바닥 광선을 쏘므로 틱 뒤에 부른다. */
        void updateAimPreview( GameObjectManager& manager );
        void deferAimPreview( TickContext& context ) const;
        /** @brief 다른 적과 겹친 만큼의 절반을 자기 쪽으로 밀어냅니다(상대도 같은 일을 한다 — 물리 없이, 유닛 수가 적다). 몸 반지름은 탄이 맞는 반지름과 같은 디렉터 값이다. */
        void separateFromEnemies( const ArenaGameModeComponent& gameMode, float3& inoutPosition ) const;
        /**
         * @brief 조준 미리보기 모양을 어빌리티 데이터에서 냅니다. 탄(`projectile`)이 있으면 탄의 사거리 · 지름 직선, `range` 만 있으면 그 반지름 원입니다.
         * @details 둘 다 없거나 탄 정의를 못 찾으면 false — 그릴 것이 없는 어빌리티다.
         */
        [[nodiscard]] static bool tryMakeAimShape( const Ability& ability, const ProjectileCatalog* pProjectiles, AreaShape& outShape );

    private:
        PROPERTY( Category = "Arena", DisplayName = "Type", Tooltip = "Player units are not pushed apart; enemies are" )
        ArenaUnitType _type{ ArenaUnitType::Grunt };
        PROPERTY( Category = "Arena", DisplayName = "Facing", Tooltip = "Face the move direction (player) or the control yaw the AI turns to its focus (enemies)" )
        PawnFacingMode _facingMode{ PawnFacingMode::ControlYaw };
        PROPERTY( Category = "Arena", DisplayName = "Ability Buttons", Tooltip = "Pawn buttons and the ability input each presses; a unit without rows presses no ability" )
        vector<ArenaAbilityButton> _listAbilityButton{};

        PROPERTY( RuntimeState )
        float3 _facing{ 0.0f, 0.0f, 1.0f }; ///< XZ 단위 벡터
        PROPERTY( RuntimeState, Min = 0.0, Max = 1.0 )
        float32 _deathRemainRatio{ 1.0f }; ///< 쓰러진 뒤 걷기까지 남은 비율(서 있으면 1 — 디렉터의 Death Linger 동안 0 으로 준다)
        PROPERTY( RuntimeState )
        uint32 _previousButtonDown{ 0 }; ///< 지난 틱에 누르고 있던 폰 버튼(뗌을 알아챈다)
        PROPERTY( RuntimeState )
        hashed_string _selectedMember{}; ///< 명령 · 보내기가 따를 일원(비면 모두). 플레이어 몸만 쓴다
        PROPERTY( NoSave, ReadOnly )
        int32 _aimingInputID{ 0 }; ///< 범위를 보이고 있는 어빌리티 입력 번호(0 = 없음). 버튼 상태에서 매 틱 다시 정한다
        PROPERTY( NoSave )
        vector<optional<int32>> _listButtonIndex; ///< `_listAbilityButton` 마다 폰 버튼의 인덱스(없으면 비어 있다)
        PROPERTY( NoSave )
        uint8                  _bButtonsResolved : 1;
        [[maybe_unused]] uint8 _reserved         : 7;
    };
} // namespace sw

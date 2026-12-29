/**
 * @file GameMacro.h
 * @brief 스킬 · 아이템 사용 순서를 엮은 매크로와 그 실행기입니다. 자동 사냥의 스킬 우선순위 규칙도 같은 실행기의 `Priority` 방식으로 돕니다.
 * @details 메이플스토리 매크로(이름 붙은 스킬 묶음), 검은사막 · 디아블로의 스킬 프리셋(글로 옮겨 나누기)을 빌렸다. 실행기는 게임 · 씬을 모르고
 *          `IGameMacroContext` 로만 조건을 묻고 행동을 낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotBar.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 조건을 묻고 행동을 내는 쪽입니다(캐릭터 · 테스트 대역). */
    class IGameMacroContext
    {
    public:
        virtual ~IGameMacroContext() = default;

        /** @brief 체력 비율(0..1)입니다. 체력이 없는 주인은 빈 값입니다. */
        virtual optional<float32> getHealthRatio() const = 0;
        /** @brief 자원 어트리뷰트의 지금 값입니다. */
        virtual optional<float32> getAttribute( const hashed_string& attribute ) const = 0;
        /** @brief 노리는 대상까지의 거리(m)입니다. 대상이 없으면 빈 값입니다. */
        virtual optional<float32> getTargetDistance() const = 0;
        /** @brief 쿨다운 · 비용 · 소지까지 보고 지금 낼 수 있으면 true 입니다. */
        virtual bool canPerform( const QuickSlotEntry& action ) const = 0;
        /** @brief 행동을 냅니다. 받아들여졌으면 true 입니다. */
        virtual bool perform( const QuickSlotEntry& action ) = 0;
    };

    /** @brief 매크로가 단계를 고르는 방식입니다. */
    ENUM()
    enum class GameMacroRunMode : uint8
    {
        Sequence ENUMERATOR( DisplayName = "Sequence" ), ///< 적은 차례대로. 못 내는 단계는 건너뛴다
        Priority ENUMERATOR( DisplayName = "Priority" ), ///< 낼 때마다 위에서부터 처음 되는 단계(자동 사냥의 스킬 우선순위)
    };

    /** @struct GameMacroStep @brief 행동 하나와 그 조건입니다. */
    REFLECT()
    struct SW_GAME_API GameMacroStep
    {
        REFLECT_BODY();

        PROPERTY()
        QuickSlotEntry _action{}; ///< 아이템(장비면 착용) · 어빌리티
        PROPERTY( Units = s )
        Duration _delay{}; ///< 낸 뒤 다음 행동까지의 지연
        PROPERTY( Min = 0, Max = 1 )
        float32 _minHealthRatio{ 0.0f };
        PROPERTY( Min = 0, Max = 1 )
        float32 _maxHealthRatio{ 1.0f };
        PROPERTY()
        hashed_string _attribute{}; ///< 비면 자원(마나 · 기력) 조건 없음
        PROPERTY()
        float32 _minAttribute{ 0.0f };
        PROPERTY()
        bool _bNeedsTarget{ false };
        PROPERTY( Min = 0, Units = m )
        float32 _minTargetDistance{ 0.0f }; ///< 대상이 이 거리 이상일 때만(원거리 기술). 0 이면 끔
        PROPERTY( Min = 0, Units = m )
        float32 _maxTargetDistance{ 0.0f }; ///< 대상이 이 거리 이하일 때만(근접 기술). 0 이면 끔

        /** @brief 체력 · 자원 · 대상 · 거리 조건이 모두 맞으면 true 입니다(쿨다운 · 비용은 `canPerform` 이 본다). 거리 조건은 대상을 요구합니다. */
        bool isMet( const IGameMacroContext& sink ) const;
    };

    /** @struct GameMacroPolicy @brief 게임이 매크로를 막거나 조이는 규칙입니다. */
    REFLECT()
    struct SW_GAME_API GameMacroPolicy
    {
        REFLECT_BODY();

        PROPERTY()
        bool _bAllowed{ true }; ///< 대전처럼 매크로를 금지하는 판은 끈다
        PROPERTY()
        bool _bOneActionPerPress{ false }; ///< 한 번 누름에 행동 하나(다음 누름이 이어서 한다)
        PROPERTY( Units = s )
        Duration _minDelay{ Duration::fromSeconds( 0.1f ) };
        PROPERTY( Min = 1 )
        int32 _maxSteps{ 16 };
        PROPERTY( Min = 1 )
        int32 _maxMacros{ 16 };
        PROPERTY()
        hashed_string _stepAttribute{}; ///< 편집 화면이 단계 조건으로 거는 자원 속성(게임마다 이름이 다르다). 비면 자원 줄이 없다
    };

    /** @struct GameMacro @brief 이름 붙은 매크로 하나입니다. */
    REFLECT()
    struct SW_GAME_API GameMacro
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _name{};
        PROPERTY()
        GameMacroRunMode _mode{ GameMacroRunMode::Sequence };
        PROPERTY( Min = 0 )
        int32 _repeat{ 1 }; ///< `Sequence` 는 바퀴 수, `Priority` 는 행동 수. 0 이면 멈출 때까지
        PROPERTY( Min = 0, Max = 1 )
        float32 _stopHealthRatio{ 0.0f }; ///< 체력 비율이 이보다 낮으면 중단한다. 0 이면 끔
        PROPERTY()
        vector<GameMacroStep> _listStep{};

        /** @brief 이름 · 단계 수 · 행동 종류가 @p policy 에 맞으면 true 입니다. */
        bool isValid( const GameMacroPolicy& policy ) const;

        /** @brief 끝에 단계를 붙입니다. 매크로 안의 매크로 · 빈 행동 · 상한 초과는 false 입니다. */
        [[nodiscard]] bool addStep( const QuickSlotEntry& action, const GameMacroPolicy& policy );
        [[nodiscard]] bool removeStep( int32 index );
        /** @brief 단계를 @p direction(-1 · +1)만큼 옮깁니다. */
        [[nodiscard]] bool moveStep( int32 index, int32 direction );
        /** @brief 지연을 @p delta 만큼 바꿉니다. 정책의 지연 하한 아래로는 내려가지 않습니다. */
        [[nodiscard]] bool adjustDelay( int32 index, float32 deltaSeconds, const GameMacroPolicy& policy );
        /** @brief @p index 번째 단계가 있으면 true 입니다. */
        bool hasStep( int32 index ) const { return 0 <= index && index < static_cast<int32>( _listStep.size() ); }

        /** @brief 저장 · 공유용 한 줄 글입니다(공백 없음). */
        string toText() const;
        /** @brief `toText` 의 글을 읽습니다. 모르는 키 · 틀린 값이 있으면 빈 값입니다(바깥 입력). */
        [[nodiscard]] static optional<GameMacro> fromText( string_view text );
    };

    /** @struct GameMacroRunner @brief 매크로 하나의 실행 위치입니다. 한 번 `advance` 에 행동은 하나까지입니다. */
    REFLECT()
    struct SW_GAME_API GameMacroRunner
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _running{}; ///< 도는 매크로. 비면 쉼
        PROPERTY()
        hashed_string _paused{}; ///< 한 번 누름에 행동 하나일 때 이어 갈 매크로
        PROPERTY()
        int32 _step{ 0 };
        PROPERTY()
        int32 _doneCount{ 0 };
        PROPERTY()
        int32 _actionCount{ 0 };
        PROPERTY()
        Countdown _wait{};

        bool isRunning() const { return _running.empty() == false; }
        /** @brief 매크로를 겁니다. 멈춰 둔 같은 매크로면 이어서 합니다. */
        void start( const hashed_string& name );
        void stop();
        /** @brief @p macro(`_running` 의 내용)를 @p deltaTime 만큼 돌립니다. */
        void advance( GameSeconds deltaTime, const GameMacro& macro, const GameMacroPolicy& policy, IGameMacroContext& sink );

    private:
        /** @brief 단계 하나를 내 봅니다. 냈으면 지연을 걸고 true 입니다. */
        bool tryStep( const GameMacroStep& step, const GameMacroPolicy& policy, IGameMacroContext& sink );
        /** @brief 행동을 낸 뒤 끝 · 일시 정지를 정합니다. */
        void completeStep( const GameMacro& macro, const GameMacroPolicy& policy );
    };
} // namespace sw

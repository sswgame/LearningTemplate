/**
 * @file SurvivalHorrorSession.h
 * @brief 생존 공포 한 판을 진행합니다. 격자 가방, 아이템 상자, 조합, 탄약, 회복, 세이브 제한, 정신력(어둠과 괴물 목격이 환각과 조준 흔들림으로 이어진다), 손전등,
 *        열쇠 문(`AreaGraph` 조건), 다이얼 자물쇠, 순서 퍼즐, 문서, 단서 보드 추리를 다룹니다.
 * @details 시간은 `update` 로만 흐르고 난수를 쓰지 않는다(결정적). 지도는 게임이 가진 `AreaGraph` 를 빌려 쓴다(방문 상태는 그쪽에 남는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedSet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{

    class Archive;
    class AreaGraph;
    class GameFlags;
    class GridInventory;
    class Inventory;

    /** @brief 퍼즐, 자물쇠, 추리의 결과입니다. */
    ENUM()
    enum class SurvivalHorrorPuzzleResult : uint8
    {
        Solved = 0,
        Progress,        ///< 순서 퍼즐에서 맞는 한 걸음이다
        Wrong,           ///< 틀렸다(벌칙이 있으면 받았다)
        AlreadySolved,   ///< 이미 풀었다(아무 일도 없다)
        LockedOut,       ///< 시도 횟수를 다 써서 더는 할 수 없다
        MissingItem,     ///< 열쇠가 없거나 추리에 쓸 단서가 없다
        Unknown,         ///< 그런 정의가 없다
        ConditionNotMet, ///< 자물쇠의 조건식(`requires`)이 거짓이다
    };

    /** @brief 세이브 결과입니다. */
    ENUM()
    enum class SurvivalHorrorSaveResult : uint8
    {
        Ok = 0,
        NoSaveItem,  ///< 잉크 리본이 없다
        NoSavesLeft, ///< 정해진 횟수를 다 썼다
        WriteFailed, ///< 쓰기가 거절됐다(저장 아이템과 횟수는 그대로다)
    };

    /** @brief `SurvivalHorrorEvent` 의 종류입니다(`SurvivalHorrorEvent::Type`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class SurvivalHorrorEventType : uint8
    {
        SanityLost = 0, ///< `_value` 는 깎인 양, `_id` 는 원인이다(괴물, 퍼즐, 추리이며 어둠에 의한 감소는 알리지 않는다)
        HallucinationStarted,
        HallucinationEnded,
        FlashlightDied, ///< 배터리가 다 되어 꺼졌다
        DoorUnlocked,   ///< `_id` 는 자물쇠이다
        PuzzleSolved,   ///< `_id` 는 다이얼 또는 순서 퍼즐이다
        DocumentRead,   ///< `_id` 는 문서이다
        ClueGained,     ///< `_id` 는 단서이다
        DeductionSolved,
        DeductionFailed,
        Combined, ///< `_id` 는 만든 아이템이다
        Saved,    ///< `_value` 는 이번까지 한 세이브 수이다
        AreaEntered,
        Count,
    };

    /** @brief 한 판에서 일어난 일을 알리는 이벤트입니다. */
    struct SurvivalHorrorEvent
    {
        using Type = SurvivalHorrorEventType; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `SurvivalHorrorEventType` 이다

        Type          _type{ Type::SanityLost };
        hashed_string _id{};
        float32       _value{ 0.0f };
    };

    /**
     * @class SurvivalHorrorSession
     * @brief 플레이어 한 명의 생존 공포 상태입니다. 카탈로그와 지도는 빌려 쓰므로 이 객체보다 오래 살아야 합니다.
     * @details 정신력은 빛 없이 어둠에 있으면 초당 깎이고(`update( dt, bInDarkness )`), 괴물을 처음 보면 그 괴물의 양만큼, 다시 보면 배율만큼 깎인다.
     *          밝은 곳에서는 지연 뒤 천천히 찬다. 비율이 임계값 아래면 환각이고(게임은 가짜 괴물과 소리를 낸다), 조준 흔들림 배율은 1 + (1 - 비율) x 최대값이다.
     *          손전등은 켜 있는 동안 배터리를 쓰고, 다 되면 꺼진다. 그 뒤의 어둠은 다시 정신력을 깎는다.
     */
    REFLECT( Abstract )
    class SW_KIT_API SurvivalHorrorSession
    {
    public:
        REFLECT_BODY();

        /**
         * @brief 새 판을 만들고 @p startArea 에 들어갑니다(비면 아직 어느 방에도 있지 않다).
         * @details 카탈로그와 방 그래프, 플래그(풀린 퍼즐과 문, 길 조건이 읽는다)를 빌린다. 격자 가방(@p inventory, 장르 고유 그릇이라 게임이 가진다)과 아이템 상자(@p itemBox, 세계 보관함)도 빌리므로 세션보다 오래 살아야 한다.
         *          아이템 정의(쓰임 조각 · 격자 모양 · 겹침 수)는 상자가 쥔 아이템 카탈로그(`Inventory::getCatalog`)에서 읽고, 격자 가방은 여기서 그 모양과 규칙의 크기로 다시 연다.
         *          그래프에 없는 시작 방, 카탈로그 없는 상자, 아이템 카탈로그에 없는 열쇠 · 조합 아이템(`SurvivalHorrorCatalog::validateItems`), 범위 밖 정신력 · 배터리 게이지 · 격자 크기 설정이면
         *          오류를 남기고 빈 값을 반환한다.
         *          `Abstract`: 카탈로그를 빌려야 서므로 리플렉션이 만들지 않는다(`$ctor` 를 내지 않는다). 기본 생성자가 없고 만들기가 실패할 수 있어서 `make` 로만 만든다: 카탈로그 없는 세션이 형식으로 없으므로 메서드가 널을 검사하지 않는다.
         */
        [[nodiscard]] static optional<SurvivalHorrorSession> make( const SurvivalHorrorCatalog& catalog, AreaGraph& areaGraph, const hashed_string& startArea, GameFlags& flags,
                                                                   GridInventory& inventory, Inventory& itemBox );

        /** @brief 시간을 진행합니다. 손전등 배터리, 어둠에서의 정신력 감소, 밝은 곳에서의 회복을 처리합니다. */
        void update( GameSeconds frameTime, bool bInDarkness );

        // ── 가방, 상자, 조합 ───────────────────────────────────────────────
        GridInventory&       getInventory() { return *_pInventory; }
        const GridInventory& getInventory() const { return *_pInventory; }
        /** @brief 바닥의 아이템을 줍습니다. 다 들어가야 줍고, 가방 확장(`bagRows`)은 담는 대신 가방 줄을 늘립니다. 못 주우면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool pickUp( const hashed_string& itemID, int32 count );
        /** @brief 가방 슬롯 하나에서 @p count 개를 상자로 넣습니다. 모자라면 false 를 반환합니다. */
        [[nodiscard]] bool storeInBox( uint32 instanceID, int32 count );
        /** @brief 상자에서 꺼내 가방에 넣고 넣은 개수를 반환합니다(슬롯이 모자란 만큼은 상자에 남습니다). */
        int32 takeFromBox( const hashed_string& itemID, int32 count );
        /** @brief 두 슬롯의 아이템을 하나씩 써서 섞습니다(약초, 화약). 레시피가 없거나 결과를 둘 슬롯이 없으면 아무것도 바꾸지 않고 false 를 반환합니다. */
        [[nodiscard]] bool combineItems( uint32 firstInstanceID, uint32 secondInstanceID );

        // ── 자원 ──────────────────────────────────────────────────────────
        /** @brief 회복, 진정, 배터리 아이템 하나를 씁니다. 쓸 수 없는 아이템이거나 이미 죽었으면 false 를 반환합니다. */
        [[nodiscard]] bool tryUseItem( uint32 instanceID );
        void               applyDamage( float32 amount );
        /** @brief 세이브를 실제로 쓰는 함수입니다. 쓰지 못하면 false 입니다. */
        using WriteSaveFunction = Delegate<bool()>;
        /**
         * @brief 세이브합니다(타자기). 규칙의 제한(횟수, 잉크 리본)을 따릅니다.
         * @details 저장 아이템과 횟수를 먼저 쓰고 @p writeSave 를 부른다(세이브에는 쓴 뒤의 상태가 담겨야 불러와서 아이템을 되찾지 못한다). 쓰기가 실패하면 둘 다 되돌리고 `WriteFailed` 다.
         */
        [[nodiscard]] SurvivalHorrorSaveResult trySave( const WriteSaveFunction& writeSave );

        // ── 공포, 빛 ─────────────────────────────────────────────────────
        /** @brief 손전등을 켜고 끕니다. 배터리가 없으면 켜지지 않고 false 를 반환합니다. */
        [[nodiscard]] bool trySetFlashlight( bool bOn );
        /** @brief 괴물을 보고, 깎인 정신력을 반환합니다(모르는 괴물은 0). */
        float32 witnessMonster( const hashed_string& monsterID );
        /** @brief 정신력을 깎습니다(퍼즐과 추리 벌칙, 초자연 전투에서 씁니다). */
        void loseSanity( float32 amount, const hashed_string& cause );
        bool isHallucinating() const { return _bHallucinating == SW_TRUE; }
        /** @brief 조준 흔들림 배율을 반환합니다(1 이면 맑은 정신입니다). */
        float32 computeAimSwayScale() const;

        // ── 퍼즐, 잠금, 지도 ─────────────────────────────────────────────
        /** @brief 가방의 열쇠로 자물쇠를 엽니다. 플래그를 세우고(`AreaGraph` 연결이 읽습니다), 정의에 따라 열쇠를 씁니다. */
        SurvivalHorrorPuzzleResult useKey( const hashed_string& lockID );
        /** @brief 다이얼 자물쇠에 번호를 넣습니다. */
        SurvivalHorrorPuzzleResult enterDialCode( const hashed_string& lockID, const vector<int32>& listDigit );
        /**
         * @brief 순서 퍼즐의 버튼 @p step(걸음 회로의 트리거 노드 id)을 누르고 결과를 그 자리에서 돌려줍니다. 틀리면 벌칙을 받고 회로가 처음 상태로 돌아갑니다.
         * @details 걸음 회로는 이벤트로 돈다(시간으로 돌지 않는다). 누름 하나가 충격 + 스텝이고, 결과를 읽은 뒤 충격이 빠진 정리 스텝을 한 번 더 돌린다.
         *          모르는 퍼즐 · 회로에 없는 버튼은 `Unknown` 이다.
         */
        SurvivalHorrorPuzzleResult pressSequenceStep( const hashed_string& puzzleID, const hashed_string& step );
        /** @brief 순서 퍼즐의 걸음 회로입니다(노드 출력 · 상태를 읽는다). 모르는 퍼즐이면 nullptr 입니다. */
        const Gimmick* findSequenceCircuit( const hashed_string& puzzleID ) const;
        /** @brief 지금 방에서 바로 이어진 방으로 갑니다. 잠긴 문이면 false 를 반환합니다. */
        [[nodiscard]] bool tryMoveTo( const hashed_string& areaID );

        // ── 문서, 단서 보드 ───────────────────────────────────────────────
        /** @brief 문서를 읽습니다(처음이면 단서가 생깁니다). 처음 읽었으면 true 를 반환합니다. */
        [[nodiscard]] bool readDocument( const hashed_string& documentID );
        bool               hasClue( const hashed_string& clueID ) const;
        /** @brief 단서 둘을 보드에서 연결합니다. 둘 다 가진 단서여야 하고, 이미 연결되어 있으면 false 를 반환합니다. */
        [[nodiscard]] bool linkClues( const hashed_string& firstClue, const hashed_string& secondClue );
        bool               unlinkClues( const hashed_string& firstClue, const hashed_string& secondClue );
        bool               isLinked( const hashed_string& firstClue, const hashed_string& secondClue ) const;
        /**
         * @brief 결론을 냅니다. 답이 맞고 필요한 연결이 보드에 모두 있어야 풀립니다(찍어서 맞히기를 막습니다).
         * @details 틀리면 정신력 벌칙을 받고, 규칙에 따라 보드의 연결을 모두 지운다. 필요한 단서를 아직 갖지 못했으면 벌칙 없이 `MissingItem` 을 반환한다.
         */
        SurvivalHorrorPuzzleResult submitDeduction( const hashed_string& deductionID, const hashed_string& answer );

        void pollEvents( vector<SurvivalHorrorEvent>& outListEvent );

        /**
         * @brief 정신력과 배터리 게이지, 본 괴물, 읽은 문서, 단서, 푼 퍼즐(이름 순), 다이얼 시도(이름 순), 순서 퍼즐의 걸음 회로 상태(카탈로그 순서), 단서 연결, 현재 위치, 체력, 세이브 수,
         *        틀린 추리 수, 손전등, 환각을 씁니다. 같은 상태면 같은 바이트가 나옵니다. 카탈로그, 빌린 격자 가방, 아이템 상자, 플래그, 방 그래프는 저장하지 않고, 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. `initialize` 전이거나, 데이터가 깨졌거나, 범위 밖 값이나 카탈로그에 없는 id 가 있으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 남은 정신력(욕구 수치 "sanity")입니다. */
        float32              getSanity() const;
        float32              getSanityRatio() const;
        const RegenGauge&    getBattery() const { return _battery; }
        const hashed_string& getCurrentArea() const { return _currentArea; }
        float32              getHealth() const { return _health; }
        bool                 isFlashlightOn() const { return _bFlashlightOn == SW_TRUE; }
        bool                 isDead() const { return _health <= 0.0f; }

    private:
        SurvivalHorrorSession( const SurvivalHorrorCatalog& catalog, AreaGraph& areaGraph, GameFlags& flags, GridInventory& inventory, Inventory& itemBox );

        void pushEvent( SurvivalHorrorEvent::Type type, const hashed_string& id, float32 value = 0.0f );
        void refreshHallucination();
        bool markSolved( const hashed_string& puzzleID, const FlagName& flag );
        /** @brief 읽은 상태가 카탈로그와 맞는지 봅니다(체력과 세이브 수의 범위, 정의가 있는 id, 다이얼 시도의 범위, 가진 단서의 연결, 그래프에 있는 방). */
        [[nodiscard]] bool isStateConsistent() const;
        /** @brief 순서 퍼즐마다 id 와 걸음 회로 상태를 씁니다(카탈로그 순서). 읽을 때 id 로 짝짓고, 적히지 않은 퍼즐은 처음 상태입니다. 모르는 id · 같은 id 둘은 거절합니다. */
        void serializeSequenceStates( StateIO& io );
        FUNCTION( TestCallable )
        void addClue( const hashed_string& clueID );

    private:
        /** @brief 순서 퍼즐 하나의 걸음 회로입니다. */
        REFLECT( DevReflect )
        struct SequenceState
        {
            REFLECT_BODY( DevReflect );
            Gimmick                    _circuit{};
            vector<GimmickFlagBinding> _listFlag{};
            int32                      _orderNode{ 0 }; ///< 결과를 내는 `Sequence` 노드(카탈로그가 하나뿐임을 보았다)
            int32                      _donePort{ 0 };  ///< `_orderNode` 의 `Done` 출력 포트 번호(판을 열 때 `Gimmick::resolveOutput` 으로 한 번 푼다)
            int32                      _stepPort{ 0 };  ///< `_orderNode` 의 `OnStep` 출력 포트 번호
        };

    private:
        PROPERTY( CustomSave )
        unordered_set<hashed_string> _uniqueSeenMonster;
        PROPERTY( CustomSave )
        unordered_set<hashed_string> _uniqueReadDocument;
        PROPERTY( CustomSave )
        unordered_set<hashed_string> _uniqueSolvedPuzzle;
        PROPERTY( CustomSave )
        unordered_map<hashed_string, int32> _mapDialAttempt; ///< 다이얼 자물쇠별 틀린 횟수
        PROPERTY( CustomSave )
        vector<SequenceState> _listSequence; ///< 순서 퍼즐마다 걸음 회로(카탈로그 순서)
        PROPERTY( RuntimeState )
        ClueBoard _clueBoard{}; ///< 가진 단서와 연결(공용 단서 보드)
        PROPERTY( NoSave )
        NotificationBuffer<SurvivalHorrorEvent> _eventBuffer;
        PROPERTY( RuntimeState )
        hashed_string                _currentArea{};
        const SurvivalHorrorCatalog* _pCatalog;
        GridInventory*               _pInventory; ///< 격자 가방(빌림)
        Inventory*                   _pItemBox;   ///< 아이템 상자(빌림, 세계 보관함)
        GameFlags*                   _pFlags;     ///< 빌린 플래그
        AreaGraph*                   _pAreaGraph;
        PROPERTY( RuntimeState )
        float32 _health{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _saveCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _wrongDeductionCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bFlashlightOn{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bHallucinating{ SW_FALSE };
        PROPERTY( NoSave )
        NeedCatalog _needCatalog{}; ///< 규칙 값으로 판을 열 때 짓는 욕구 표(정신력 하나, 시간 단위는 초). 싣지 않는다
        PROPERTY( RuntimeState )
        NeedSet _needs{};
        PROPERTY( RuntimeState )
        RegenGauge _battery{};
    };
} // namespace sw

/**
 * @file GameStateSnapshot.h
 * @brief 게임 상태 스냅샷 봉투(씬 오브젝트 · 파생의 리플렉션 상태 · 컴포넌트 상태)를 쓰고 읽습니다.
 * @details `GameInstance` 가 값으로 들고 읽은 뒤 복원 훅(`onAfterStateDeserialize`)을 부른다.
 *          봉투 형식과 씬 오브젝트 직렬화가 게임 인스턴스의 흐름(팩 설정 · 씬 흐름 · 세션)과 섞이지 않게 따로 섰다(언리얼 `USaveGame` 직렬화 도우미 자리).
 *          게임 범위 서비스가 아닌 까닭: 봉투는 그 인스턴스의 훅과 함께만 뜻이 있다 — 찾아 쓰는 다른 쪽이 없다.
 *          스레드: 게임 스레드에서만 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class GameObject;
    class GameObjectManager;
    class FrameTimeBudget;
    struct SaveBody;
    struct SaveEnvelope;
    struct TypeInfo;

    /** @brief 봉투 읽기(`GameStateSnapshot::readEnvelope`)가 진 까닭입니다 — 부르는 쪽은 씬이 그대로인지에 따라 세이브를 막을지 정한다. */
    ENUM()
    enum class SnapshotRestoreFailure : uint8
    {
        Rejected,    ///< 검증에서 졌다 — 씬 · 상태 인스턴스는 건드리지 않았다
        SceneBroken, ///< 검증을 지난 뒤 교체에서 졌다 — 씬은 비워졌고 일부만 섰다(세이브를 막는다)
    };

    /**
     * @class GameStateSnapshot
     * @brief 상태 스냅샷 봉투 하나의 형식입니다. 실을 컴포넌트 타입은 정의한 쪽이 코덱 표(`ComponentStateCodec`)에 올린다.
     * @details 쓰기: `beginCapture`(저장소를 비우고 코덱이 있는 타입의 상태를 싣는다) → `writeEnvelope`.
     *          읽기: `readEnvelope`(씬 · 리플렉션 상태 · 컴포넌트 상태를 되살리고 코덱이 있는 타입에 상태를 돌려준다) → 부르는 쪽 훅.
     *          씬 활성화처럼 프레임에 나눠 읽는 자리는 `beginRestore` → `advanceRestore` 를 쓴다.
     */
    class SW_GAME_API GameStateSnapshot
    {
    public:
        /** @brief 봉투 머리에 실린 이 세이브의 정보입니다(불러올 씬 · 미니게임 칸 · 불러오기 목록 · 이어 하기의 플레이 시간). */
        struct SaveHeader
        {
            string           _sceneID;               ///< 찍은 씬의 지금 에셋 id(씬 없이 찍었으면 빈 글)
            vector<uint8>    _minigameBytes;         ///< 찍을 때의 미니게임 칸 스택 바이트(미니게임 밖이면 빈 바이트)
            vector<uint8>    _worldBytes;            ///< 찍을 때의 월드 이동 상태 바이트(떠난 월드의 보관분 — `WorldSubsystem::writeSaveState`, 없으면 빈 바이트)
            float64          _playTime{ 0.0 };       ///< 찍을 때까지의 플레이 시간(초)
            UnixMilliseconds _savedTime{ 0 };        ///< 찍은 벽시계 시각(UTC)
            bool             _bSameProcess{ false }; ///< 이 실행이 찍은 세이브다

            /** @brief @p now 까지 게임이 꺼져 있던 시간입니다. 이 실행이 찍었거나 시각이 없거나 시계가 거꾸로면 0 입니다. */
            Duration computeAwayTime( UnixMilliseconds now ) const
            {
                const int64 milliseconds = now.count() - _savedTime.count();
                // shortcut: 기기 시계를 믿는다(앞으로 돌리면 방치 보상이 는다). 상한은 쓰는 쪽이 두고, 온라인 저장을 붙이면 서버 시각으로 바꾼다
                return _bSameProcess || _savedTime.count() == 0 || milliseconds <= 0 ? Duration::zero() : Duration::fromMilliseconds( milliseconds );
            }
        };

        /**
         * @brief 씬 섹션에 쓴 오브젝트 하나의 바이트(정체 + 반사 상태)입니다. 목적이 다른 봉투를 잇달아 쓰는 쪽이 목록을 들고 두 쓰기에 넘긴다(`writeEnvelope` → `writeSaveBody`).
         * @details 둘째 쓰기는 목적에 따라 달라지는 오브젝트만 다시 직렬화하고 나머지는 이 바이트를 잇는다. 오브젝트를 가리키므로 씬이 바뀌기 전(같은 호출 안)에만 쓴다.
         */
        struct ObjectWrite
        {
            const GameObject* _pObject{ nullptr };
            vector<uint8>     _bytes{};
            bool              _bWritten{ false };
            bool              _bPurposeDependent{ false }; ///< 스냅숏과 세이브의 바이트가 다르다(`ObjectSaveParams::_pOutPurposeDependent`)
        };

        /** @brief 빈 스냅샷입니다. */
        GameStateSnapshot();
        /** @brief 남은 읽기(`RestoreProgress`, .cpp 의 형식)를 함께 버립니다. */
        ~GameStateSnapshot();

        GameStateSnapshot( const GameStateSnapshot& )            = delete;
        GameStateSnapshot& operator=( const GameStateSnapshot& ) = delete;

        /**
         * @brief 쓰기 1 단계: 코덱이 있는 컴포넌트의 상태를 씬 섹션에 실을 오브젝트마다 뜹니다. 부르는 쪽은 그 뒤 `writeEnvelope` 로 잇는다.
         * @details 상태에서 다시 세운 오브젝트는 걷지 않는다. 파생으로 적혀 씬 섹션에 실리지 않고, 씬 몫이 (주인, 세운 컴포넌트 차례, 차례 열쇠)를 실어 복원이 짝짓는다(`Component::recordSpawnedChild`).
         *          파생 몸의 상태는 주인의 기록에, 셀 · 레이어 · 하위 레벨 오브젝트의 상태는 씬 몫에 실리므로 여기서 따로 뜨지 않는다.
         *          뜬 상태는 목적을 가리지 않고 다음 `beginCapture` 까지 남는다. 같은 틱에 목적이 다른 봉투를 둘 쓰는 쪽(미니게임이 덮는 씬)은 한 번만 뜬다.
         *          앞 틱이 워커에 넘긴 일(물리 스텝)은 여기서 합류한다. 워커가 읽는 동안 씬이 바뀌지 않는다.
         *          오브젝트를 워커에 나눠 뜬다. 코덱의 쓰기(`serializeState`)는 값을 바꾸지 않고, 파생 몸은 주인만 뜨므로 한 컴포넌트를 두 스레드가 쓰지 않는다.
         * @return 오브젝트마다 상태를 떴으면 true 입니다. 하나라도 못 떴으면(`ComponentStateCodec::captureObject` 가 false) 뜬 것을 모두 버리고 false 이다 — 부르는 쪽은 `writeEnvelope` 로 잇지 않고 찍기를 거절한다.
         */
        [[nodiscard]] bool beginCapture();
        /**
         * @brief 쓰기 2 단계: 봉투(머리 · 씬 오브젝트 · @p pStateInstance 의 리플렉션 상태 · 컴포넌트 상태 · 씬 몫)를 한 번 직렬화해 @p outBytes 에 담습니다.
         * @details 씬 몫은 늘 올라 있는 오브젝트의 파일 id · 스트리밍 셀 상태 · 데이터 레이어 상태다 — 셀 · 레이어 묶음에 든 오브젝트는 씬 섹션에서 빼고 그 상태로 싣는다
         *          (`SceneStreamingSubsystem::Grid::captureSaveState` · `SceneDataLayerSubsystem::captureSaveState`).
         * @param playTime 찍을 때까지의 플레이 시간(초)과 저장 시각은 머리에 싣는다(`readSaveHeader`).
         * @param minigameBytes 찍은 미니게임 칸 스택(`MinigameStack::writeSaveState`) — 머리에 실어 불러오기가 씬을 열기 전에 읽는다. 미니게임 밖이거나 세이브가 아니면 빈 바이트다.
         * @details 씬이 없는 것은 실패가 아니다(빈 섹션). 씬 오브젝트나 리플렉션 상태를 하나라도 싣지 못하면 false 입니다(이유는 직렬화기가 알린다).
         *          @p pStateType 이나 @p pStateInstance 가 없으면 리플렉션 섹션은 비었다.
         * @param pInOutListObject 있으면 쓴 오브젝트 바이트를 담아 둔다 — 같은 틱에 바로 이어 쓰는 `writeSaveBody` 에 넘긴다. 담긴 목록을 주면 목적에 따라 달라지는 오브젝트만 다시 쓴다.
         */
        [[nodiscard]] bool writeEnvelope( SerializePurpose purpose, const TypeInfo* pStateType, const void* pStateInstance, float64 playTime, const vector<uint8>& minigameBytes, vector<uint8>& outBytes,
                                          vector<ObjectWrite>* pInOutListObject = nullptr );
        /**
         * @brief 읽기: 같은 목적으로 쓴 봉투를 읽어 씬 오브젝트 · 리플렉션 상태 · 컴포넌트 상태를 되살리고, 코덱이 있는 타입마다 실어 둔 상태를 돌려줍니다.
         * @details 두 단계다. 1) 검증 — 봉투를 끝까지 읽고 씬은 분리된 오브젝트 매니저에, 리플렉션 상태는 새로 만든 사본에 풀어 본다. 지금 씬과 @p pStateInstance 는 건드리지 않는다.
         *          2) 교체 — 검증을 지난 봉투만 활성 씬을 비우고 채운다. 언리얼 `LoadGameFromSlot` 이 별도 `USaveGame` 으로 풀고 월드는 성공 뒤에만 건드리는 나눔이다.
         *          성공하면 읽은 머리를 돌려주고(부르는 쪽이 `readSaveHeader` 로 다시 풀지 않는다) 부르는 쪽은 읽기 훅을 부른다. 실패하면 훅을 부르지 않고, 까닭이 `Rejected`(아무것도 바꾸지 않았다)인지
         *          `SceneBroken`(교체 중에 졌다 — 세이브를 막아야 한다)인지 돌려준다.
         *          머리의 씬 정체(찍을 때 활성 씬의 에셋 id)가 지금 활성 씬과 다르면 `Rejected` 다 — 그 씬을 연 뒤에 읽는다(`readSaveHeader` 로 먼저 본다).
         *          리플렉션 상태가 있으면 그 타입은 기본 생성할 수 있어야 한다(검증 사본) — 아니면 `Rejected` 다.
         *          머리의 프로세스 토큰은 같은 프로세스에서 원래 id 를 되살리는 빠른 길만 고른다. 다른 실행의 봉투는 새 id 를 받는다.
         * @param pOutMapObjectID 있으면 성공 때 씬 섹션 오브젝트의 찍을 때 id → 지금 id 표를 담는다(같은 프로세스면 같은 값). 봉투 밖에서 오브젝트 id 로
         *        짝지은 상태(리플레이 키의 물리 상태)가 이 표로 지금 오브젝트를 찾는다.
         */
        [[nodiscard]] expected<SaveHeader, SnapshotRestoreFailure> readEnvelope( SerializePurpose purpose, const TypeInfo* pStateType, void* pStateInstance, const void* pInBuffer,
                                                                                 uint32 size, unordered_map<uint64, uint64>* pOutMapObjectID = nullptr );
        /**
         * @brief 읽기를 여러 프레임에 나눠 시작합니다. 봉투의 머리와 섹션을 여기서 복사해 읽으므로 @p pInBuffer 는 이 호출 뒤에 없어도 됩니다. 앞에 남아 있던 읽기는 버립니다.
         * @details 하는 일과 차례 · 결과는 `readEnvelope` 과 같다(같은 몸통이다). 남은 일은 `advanceRestore` 가 잇는다. 끝날 때까지 활성 씬을 틱하지 않는 자리(씬 활성화)에서만 쓴다 —
         *          교체에 들어가면 씬이 일부만 선 채 프레임이 지난다. @p pStateType · @p pStateInstance 는 끝날 때까지 살아 있어야 한다.
         */
        void beginRestore( SerializePurpose purpose, const TypeInfo* pStateType, void* pStateInstance, const void* pInBuffer, uint32 size );
        /**
         * @brief 시작한 읽기를 시작한 @p budget 이 닳을 때까지 잇습니다. 다 했으면 true, 남았으면 false 이고, 졌으면 `readEnvelope` 과 같은 까닭입니다. 끝났으면(성공 · 실패) 읽기를 놓습니다.
         * @details `findRestorePurpose` 가 있음을 돌려줄 때만 부른다.
         */
        [[nodiscard]] expected<bool, SnapshotRestoreFailure> advanceRestore( const FrameTimeBudget& budget );
        /** @brief 이어 할 읽기의 목적입니다. 시작하지 않았거나 다 했거나 시작한 뒤 활성 씬이 바뀌었으면(남은 읽기는 새 씬의 것이 아니다) 없음입니다. */
        [[nodiscard]] optional<SerializePurpose> findRestorePurpose() const;
        /** @brief 남은 읽기를 버립니다(활성 씬이 바뀌었거나 인스턴스가 내려갈 때). 교체에 들어간 씬은 일부만 선 채 남는다. */
        void discardRestore();
        /**
         * @brief 옛 판 봉투 @p inoutBytes 를 이 빌드의 판까지 제자리에서 올립니다(형식의 단계 `StateFormatDesc`) — 슬롯에서 읽은 바이트를 풀기 전에 한 번 부른다. 이 판이면 할 일이 없다.
         * @return 빠진 단계 · 단계 실패면 오류를 남기고 false 입니다(@p inoutBytes 는 중간 판일 수 있다 — 쓰지 않는다). 머리가 없거나 새 판인 바이트는 true 다(읽기가 까닭을 남기고 거절한다).
         */
        [[nodiscard]] static bool upgradeEnvelope( vector<uint8>& inoutBytes );
        /**
         * @brief 세이브 목적(`SaveGame`)의 본문(머리 뒤 섹션)만 @p outBody 에 한 번 직렬화합니다. `beginCapture` 뒤에 부른다. 실패 조건은 `writeEnvelope` 와 같다.
         * @details 같은 틱에 찍는 두 세이브 봉투는 미니게임 칸 스택만 다르다 — 미니게임에 들어가기 직전의 자동 저장(바깥 칸 스택)과 덮인 씬의 세이브 사본(빈 칸 스택).
         *          씬을 두 번 직렬화하지 않고 본문 하나를 `wrapSaveEnvelope` 로 칸 스택만 달리 감싼다. 목적이 `SaveGame` 으로 고정이라 다른 목적의 본문이 세이브로 나갈 길이 없다.
         * @param pInOutListObject `writeEnvelope` 과 같다.
         */
        [[nodiscard]] bool writeSaveBody( const TypeInfo* pStateType, const void* pStateInstance, SaveBody& outBody, vector<ObjectWrite>* pInOutListObject = nullptr );
        /** @brief 세이브 본문 @p body 에 지금 활성 씬 · 콘텐츠 구성 · @p minigameBytes · @p worldBytes · @p playTime 의 머리를 붙인 세이브 봉투를 만듭니다. 머리 차례는 `writeEnvelope` 와 같은 함수가 쓴다. */
        [[nodiscard]] static SaveEnvelope wrapSaveEnvelope( float64 playTime, const vector<uint8>& minigameBytes, const vector<uint8>& worldBytes, const SaveBody& body );
        /**
         * @brief 봉투의 머리만 읽어 이 세이브의 정보를 돌려줍니다. 머리가 없거나 판이 다르거나 잘렸거나 그 씬이 없으면 없음입니다(까닭은 알린다).
         * @details 섹션은 풀지 않는다 — 불러오기가 그 씬을 먼저 열지 정하는 자리다(언리얼 게임이 세이브의 맵 이름을 보고 `OpenLevel` 하는 것과 같다).
         */
        [[nodiscard]] static optional<SaveHeader> readSaveHeader( const void* pInBuffer, uint32 size );
        /** @brief 활성 씬의 에셋 id(`Scene::getSourcePath`)입니다 — 봉투 머리의 씬 정체가 이것이다. 활성 씬이 없으면(씬 없는 스냅샷) 빈 글입니다. */
        [[nodiscard]] static string findActiveSceneID();

    private:
        struct ObjectRead;
        struct RestoreProgress;
        struct RestoredState;

        /** @brief 읽기(`RestoreProgress`)의 단계입니다. 적힌 차례로 돕니다. `Replace` 앞까지가 검증이라 지금 씬과 상태 인스턴스를 건드리지 않습니다. */
        ENUM()
        enum class RestoreStep : uint8
        {
            ProbeObjects,    ///< 씬 섹션을 분리된 매니저에 풀어 본다
            ReleaseProbe,    ///< 풀어 본 매니저를 버린다
            ProbeState,      ///< 리플렉션 상태를 새 사본에 풀어 본다
            Replace,         ///< 활성 씬을 비우고 저장 때의 원점으로 돌린다
            Objects,         ///< 활성 씬에 오브젝트를 만들고 읽는다
            ScenePart,       ///< 파일 id · 셀 · 레이어 · 하위 레벨 상태를 얹는다
            ReflectedState,  ///< 상태 인스턴스에 리플렉션 상태를 푼다
            ComponentStates, ///< 오브젝트마다 컴포넌트 상태를 돌려준다
            HeldContent,     ///< 찍을 때 올라 있던 셀 · 레이어 · 하위 레벨을 짓는다
            BeginPlay,       ///< 다시 세운 컴포넌트를 시작한다
            Derived,         ///< 주인이 다시 세운 파생 오브젝트를 짝짓는다
            Done,            ///< 끝났거나 졌다
        };

        /** @brief 씬 섹션이 담은 씬 오브젝트 데이터의 형식입니다(`ObjectRead`). */
        ENUM()
        enum class GameObjectFormat : uint8
        {
            WithIdentity,    ///< 오브젝트마다 id + 상태. 다른 실행에서 찍은 것이라 id 는 읽고 버립니다(새 id).
            RestoreIdentity, ///< 오브젝트마다 id + 상태. 같은 프로세스에서 찍었으므로 원래 id 를 복원합니다(핫 리로드).
        };

        /** @brief `serializeGameObjects` 의 결과입니다. 씬이 없는 것과 오브젝트를 못 쓴 것을 가른다(앞의 것은 지원하는 사용법, 뒤의 것은 세이브 실패). */
        ENUM()
        enum class GameObjectWrite : uint8
        {
            Written,      ///< 씬 섹션을 썼다
            NoScene,      ///< 활성 씬이나 게임 창구가 없다. 아무것도 쓰지 않았다
            ObjectFailed, ///< 오브젝트 하나를 못 썼다(이유는 로그에 있다). 쓰던 바이트는 부르는 쪽이 버린다
        };

        /**
         * @brief 씬 안의 모든 유효 GameObject 를 바이너리로 직렬화해 @p outBytes 뒤에 덧붙입니다. 스트리밍 셀 · 데이터 레이어 묶음 · 하위 레벨에 든 오브젝트는 뺍니다(그 상태로 싣는다 — `Scene::PartMembership`).
         * @details 오브젝트마다 상태 앞에 런타임 id(`ObjectIdentity`)를 싣습니다. 같은 프로세스에서 복원하면(핫 리로드)
         *          `GameObjectHandle` · `ComponentHandle` 이 그 너머로도 이어집니다.
         *          @p inoutListObject 가 비었으면 씬에서 모으고, 담겼으면 목적에 따라 달라지는 것만 다시 쓴다.
         */
        [[nodiscard]] GameObjectWrite serializeGameObjects( SerializePurpose purpose, vector<ObjectWrite>& inoutListObject, vector<uint8>& outBytes ) const;
        /**
         * @brief 봉투 머리 뒤의 섹션 셋(씬 오브젝트 · 파생의 리플렉션 상태 · 씬 몫)을 @p arch 에 덧붙입니다. `writeEnvelope` 와 `writeSaveBody` 가 같은 몸통을 쓴다.
         * @details `beginCapture` 가 뜬 상태를 읽기만 한다. 씬 오브젝트나 리플렉션 상태를 하나라도 싣지 못하면 false 입니다.
         */
        [[nodiscard]] bool writeBody( SerializePurpose purpose, const TypeInfo* pStateType, const void* pStateInstance, vector<ObjectWrite>* pInOutListObject, Archive& arch );
        /** @brief `beginCapture` 가 뜬 오브젝트 하나의 컴포넌트 상태입니다. 오브젝트마다 제 칸이라 여럿을 나눠 뜬다. */
        struct CapturedState
        {
            const GameObject* _pObject{ nullptr }; ///< 뜨는 동안만 쓴다(`beginCapture` 안)
            uint64            _objectID{ 0 };
            vector<uint8>     _bytes{};
            bool              _bCaptured{ false }; ///< 코덱이 모두 썼다
        };
        /** @brief 뜬 상태를 오브젝트 id 차례로 찾습니다(`serializeGameObjects`). 뜨지 않은 오브젝트면 nullptr 입니다. */
        const CapturedState* findCapturedState( uint64 objectID ) const;

    private:
        vector<CapturedState> _listCapturedState; ///< `beginCapture` 가 뜬 씬 섹션 오브젝트(id 오름차순, 다음 `beginCapture` 가 비운다)

        unique_ptr<RestoreProgress> _pRestore; ///< 여러 프레임에 나눠 하는 읽기(`beginRestore`)다. 없으면 이어 할 것이 없다
    };
} // namespace sw

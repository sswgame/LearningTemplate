/**
 * @file SceneStreamingSubsystem.h
 * @brief 스트리밍하는 씬의 셀을 스트리밍 원점 둘레로 올리고 내리는 씬 서브시스템입니다(언리얼 World Partition 의 런타임 스트리밍 · `UWorldPartitionSubsystem` 자리).
 *
 * [데이터]
 * 쿠커가 스트리밍하는 씬(`SceneSettings::_bStreaming`)의 씬 오브젝트를 셀로 나눠 쿠킹본에 싣는다(`SceneDocument::_listStreamingCell`). 씬이 그 문서를 지을 때
 * 늘 올라 있는 씬 오브젝트만 짓고 셀은 이 서비스에 넘긴다(`Scene::instantiate` → `beginScene`). XML 로 연 씬(에디터 · Dev)에는 셀이 없어 모든 씬 오브젝트가 늘 올라 있다.
 *
 * [갱신: 씬 프레임의 `DestroyPost` 단계, 게임 스레드] 언리얼 World Partition 의 셀 스트리밍과 같은 단계다. 색인만 상주, 내용은 비동기 로드, 오브젝트 짓기는 시간 예산.
 * 1. 내리기: 올라 있거나 올리는 중인 셀 중 모든 원점에서 로딩 반경 + 여유(`SceneSettings::_unloadMargin`)보다 멀거나 레이어가 꺼진 셀을 되돌린다 — 경계에서 올림 · 내림이 번갈지 않게.
 *    읽는 중이면 읽기를 취소하고, 지어 있으면 오브젝트의 지금 상태를 셀 씬 오브젝트로 떠 둔 뒤(`Scene::captureCellNodes`) 내린다 — 다시 올리면 그 상태로 짓는다(상태 보존).
 * 2. 읽기: 원점마다 로딩 반경 안의 셀(`StreamingCellGrid::computeCellsInRadius`, 합집합) 중 내용이 없는 셀을 가까운 순으로 프레임당 `_maxCellLoadsPerFrame` 개까지
 *    쿠킹본의 구간으로 비동기로 읽는다(`AssetIO::readBinaryAssetAsync` — IO 스레드가 읽고 태스크 워커가 씬 오브젝트 목록으로 푼다, `SceneDocument::readStreamingCellContent`).
 * 3. 짓기: 내용이 온 셀이 쓸 프리팹을 비동기로 다 읽은 뒤(`SceneContentPreload` — 결정적 실행은 기다리지 않는다) 가까운 순으로 게임 스레드에서 씬 오브젝트 단위로 짓는다(`Scene::beginCellBuild` · `continueCellBuild`). 시간 예산(`_addToWorldBudgetMicroseconds`, 언리얼 AddToWorld 시간 예산)에
 *    닿으면 셀 한가운데서도 멈추고 다음 프레임에 잇는다 — 짓는 중인 셀을 먼저 잇고, 프레임마다 씬 오브젝트 하나는 짓는다. 다 짓기 전의 오브젝트는 드러나지 않고(병합 · 틱 · 시작 · 등록 밖)
 *    다 지은 뒤 배치를 잇고 한 번에 드러난다(언리얼 레벨 가시성 단계). 셀의 씬 오브젝트는 같은 셀이나 늘 올라 있는 씬 오브젝트만 가리키므로(쿠커가 검사했다) 셀 하나를 따로 지어도 참조가 끊기지 않는다.
 * 셀의 오브젝트는 셀마다 id 목록으로 묶어 함께 내린다(`Scene::unloadCell`). 이 단계에서 만든 오브젝트는 다음 프레임의 병합 단계에서 틱에 든다.
 *
 * [조각 경계] 조각을 올릴지 · 내릴지는 셀 사각형이 아니라 조각의 경계(`StreamingCellBounds` — 셀 사각형 + 쿠커가 잰 내용 경계)로 잰다(언리얼 런타임 셀의 내용 경계). 소속은 자리(피벗)로 정하므로
 * 셀보다 큰 건물 · 바닥은 피벗 셀이 반경 밖이어도 몸이 반경 안일 수 있다. 원점 둘레 셀을 훑을 때는 셀을 넘어 덮는 조각을 표(`_mapCoverIndex`)로 함께 찾는다.
 *
 * [비용] 프레임의 일은 올라 있거나 올리는 중인 조각(`_listActive`)과 원점 둘레에 묶인다 — 받은 조각 전체를 훑지 않는다. HLOD 대리는 단계가 바뀐 조각만 맞춘다(`_listHLODDirty`).
 *
 * [셀 경계 — 소속은 내릴 때 자리로]
 * 쿠커가 정한 소속은 처음 값일 뿐이다. 셀을 내리는 프레임에 루트 오브젝트마다 지금 자리(primary 씬 컴포넌트, 쿠커와 같은 식)의 셀을 다시 본다(`regroupObjects`).
 * - 셀이 든 오브젝트가 다른 셀 자리에 있으면 같은 레이어 집합의 그 셀 조각으로 옮긴다 — 그 조각이 올라 있으면(또는 반경 안이라 지금 만든 빈 조각이면) id 만 옮겨 살려 두고,
 *   내려가 있으면 그 오브젝트를 떠서 조각의 떠 둔 상태에 합친다(쿠킹 내용만 든 조각은 들어온 씬 오브젝트 `_listArrivedNode` 에 두었다가 다음 짓기에서 같은 배치로 짓는다).
 *   주인 셀이 남고 옮길 셀이 반경 안인데 아직 오르지 않았으면 다음에 본다(사라졌다 나타나지 않게). 옮길 셀이 실패한 조각이면 주인 셀과 함께 떠 둔다.
 * - 어느 셀에도 들지 않은 런타임 스폰(늘 올라 있음 표시 `GameObject::_bAlwaysLoaded` 가 없고 자리가 있는 루트 — 레이어 묶음 · 하위 레벨 · 파생 오브젝트 제외)은 반경 밖이면 그 자리 셀에 든다(유니티 Additive 씬의 "새 오브젝트는 활성 씬에").
 *   네트워크로 복제하는 스폰(`NetObjectTableSubsystem` 생성 번호 — MMO 씬 오브젝트를 세운 오브젝트 등)은 넣지 않는다(존재는 서버가, 보임은 복제기 관심 영역이 정한다). 원점이 하나도 없으면 스폰을 넣지 않는다.
 * 셀을 넘는 참조는 약한 참조다 — 갈라진 뒤 다시 지으면 빈 핸들로 이어진다(배치 규칙).
 *
 * [바닥 없는 물리] 자리 셀에 있거나 경계가 그 자리를 덮는 문서의 조각(켜진 레이어)이 올라 있지 않으면 바닥이 없다(`isFloorMissing` — 바닥이 될 정적 바디가 그 조각에 있을 수 있다).
 * 물리(`ScenePhysicsSubsystem`, 층이 위)가 프레임마다 이것을 물어 동적 강체 · 캐릭터 컨트롤러를 시뮬레이션에서 빼고, 셀이 오르면 풀어 지금 트랜스폼에서 바디를 다시 만든다.
 * 문서의 조각이 없는 셀(늘 올라 있는 지형만)은 바닥이 있다고 본다.
 *
 * [세이브] 떠 둔 상태는 목적 `Snapshot` 이다(런타임 칸까지 — `Scene::captureCellNodes`). 세이브 봉투(`GameStateSnapshot`)는 셀이 든 오브젝트를 씬 섹션에서 빼고(`Scene::PartMembership`)
 * 조각마다 문서 내용에서 달라진 상태를 따로 싣는다(`captureSaveState`, 올라 있으면 지금 떠서). 복원은 매니저를 비우면 조각을 문서 내용으로 되돌리고(`onSceneCleared`, 월드는 놓지 않는다)
 * 세이브의 상태를 얹는다(`applySaveState`) — 다음 갱신이 원점 둘레를 그 상태로 짓는다. 짓기는 씬 오브젝트를 모두 숨긴 채 만들고 배치를 이은 뒤 한 번에 드러내 등록하므로
 * 물리 · 내비 · AI 는 서로가 모두 선 뒤에 찾는다.
 * 결정적 실행(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`)은 읽기를 그 프레임에 기다리고 예산 없이 짓는다(`FrameTimeBudget` 이 무제한이 된다) — 도착이 워커 순서에 달리지 않게.
 *
 * [데이터 레이어]
 * 한 좌표에 레이어 집합마다 셀 조각이 하나씩 있다(`SceneDocument::StreamingCell::_listDataLayer`, 언리얼 World Partition 의 런타임 셀과 같다). 조각은 범위 안이고 레이어가 모두 켜졌을 때 오른다.
 * 쿠커가 집합이 작은 조각을 앞에 두고, 짓기는 같은 좌표의 앞 조각(켜진 것)이 지어진 뒤에만 뒤 조각을 짓는다 — 읽기가 어느 순서로 끝나도 레이어 조각이 레이어 없는 조각을 파일 id 로 가리켜 끊기지 않는다.
 *
 * [원점]
 * 클라이언트는 화면 뷰 목록(`SceneViewSet::collect`)의 카메라 자리들이다(`Scene::update` 가 프레임마다 `setCameraSources` 로 넣는다). 서버처럼 원점이 여럿이면(접속자마다) 게임 코드가
 * `setExternalSources` 로 프레임마다 넣는다 — 한 번 넣으면 카메라 자리는 쓰지 않는다. 원점이 없으면 아무 셀도 원하지 않는다.
 * MMO 서버는 복제기가 관찰자 자리를 넣는다(`MMOReplicator::feedStreamingSources`). 복제기의 관심 영역 격자도 바탕 씬의 격자(`Grid::getCellGrid`)다.
 * 원점마다 반경 · 우선순위가 있다(`StreamingSource`, 언리얼 World Partition 스트리밍 소스). 올리는 셀은 원점 반경의 합집합이고, 읽기 차례는 셀을 덮는 원점 중
 * 가장 급한 우선순위 → 가까운 거리, 내리기는 모든 원점에서 (그 원점 반경 + 여유) 밖이다. 카메라 원점은 월드 설정의 로딩 반경 · `Normal` 이다(바깥 원점은 반경을 늘 함께 준다).
 *
 * [격자]
 * 셀 표 하나와 그 단계 전이가 `Grid` 다. 이 서비스는 격자 목록 하나와 모든 격자가 함께 보는 것(원점 · 변경 번호)을 든다. 0 번은 바탕 씬의 격자(호스트)로 늘 있고, 그 뒤는 셀을 나눈 하위 레벨마다 하나다(`addSubLevel`).
 * 원점은 갱신마다 격자의 자리만큼 옮겨 넘기고, 바닥 · 변경 경계는 모든 격자를 묻는다. 갱신은 하위 레벨을 더한 순서대로 먼저, 호스트를 마지막에 한다. 짓기 예산은 격자마다 제 월드 설정의 것이다.
 * 셀 하나 · 로드 큐 · 세이브 몫처럼 격자 하나에 묻는 것은 `getHostGrid` · `findSubLevelGrid` 로 그 격자에 바로 묻는다.
 * shortcut: 하위 레벨 셀은 내비메시 타일 · 리플레이 · MMO 관심 영역 · 감시 값(`getCellCount`)에 들지 않고, 회전해 놓은 하위 레벨은 받지 않는다. 그 소비처가 하위 레벨 셀을 읽어야 할 때 올린다.
 *
 * [HLOD]
 * 쿠커가 셀 조각마다 정적 메시를 인스턴스 메시 · 머티리얼마다 합친 메시로 모은 대리 씬 오브젝트(늘 올라 있음, 조각의 레이어)를 굽고 조각에 그 파일 id 를 적는다(`SceneDocument::StreamingCell::_hlodFileID`).
 * 조각이 올라 있지 않으면(내려감 · 읽는 중 · 짓는 중 · 실패) 대리를 켜 두고, 다 지어 드러나면 끈다(`updateHLODVisibility` — 갱신 끝, 짓기 뒤). 짓는 동안은 대리가 남아 구멍이 나지 않는다.
 *
 * [우선순위 공유] 셀 읽기 차례 · IO 우선순위와 텍스처 밉 차례 · IO 우선순위가 같은 값이다(`computePriorityAt` — 그 자리 셀을 덮는 원점 중 가장 급한 것).
 * 메시는 셀을 지을 때 컴포넌트가 읽기를 거므로 셀 짓기 차례(같은 키)를 따른다 — 메시 LOD 스트리밍은 없다.
 *
 * [로드 큐] 지난 갱신의 올릴 셀 줄(`_listScratchLoadKey`: 우선순위 → 거리 차례)을 공개 읽기(`collectLoadQueue` · HLOD 대리 수)로 낸다. 개발 명령 `world.streamqueue` · 감시 값 `Scene.PendingCellCount` 가 읽는다
 * (언리얼 `UWorldPartitionStreamingPolicy` 가 스트리밍 상태를 공개 함수로 내고 디버그 그리기가 그것을 읽는 자리).
 *
 * [셀 내용]
 * 쿠킹본에서 읽은 셀은 색인(좌표 · 레이어 · 내용 구간)만 들고(`SceneDocument::StreamingCell::hasFileContent`), 지은 뒤에는 읽은 씬 오브젝트를 버린다 — 다시 올리면 다시 읽는다.
 * 내린 적이 있는 셀은 떠 둔 상태를 들고 그것으로 짓는다(읽지 않는다). 쿠커가 메모리에서 나눈 문서(쿠커 · 테스트)는 셀 내용이 이미 메모리에 있어 읽기 없이 짓기로 간다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneContentPreload.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSettings.h"
#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FrameTimeBudget;
    class GameObject;
    class GameObjectManager;
    class Scene;

    /** @brief 셀 조각 하나의 단계입니다(언리얼 World Partition 셀의 Unloaded → Loading → Loaded → Activated 자리). 이름은 `EnumNameCache::getEnumName` 으로 읽는다(개발 도구의 로드 큐). */
    ENUM()
    enum class StreamingCellState : uint8
    {
        Unloaded, ///< 오브젝트가 없다. 내용은 `_bContentHeld` 이면 `_listNode` 에 있다
        Loading,  ///< 쿠킹본의 구간을 읽는 중이다(`_pRead`)
        Ready,    ///< 내용(`_listNode`)이 있고 짓기를 기다린다
        Building, ///< 씬 오브젝트 단위로 짓는 중이다(`_pBuild`) — 지은 오브젝트는 아직 드러나지 않았다
        Loaded,   ///< 오브젝트를 지었다(`_listObjectID`)
        Failed,   ///< 읽기 · 짓기가 실패했다 — 다시 시도하지 않는다(프레임마다 같은 오류를 내지 않게)
    };

    /**
     * @class SceneStreamingSubsystem
     * @brief 파일 머리말 참고.
     */
    class SW_API SceneStreamingSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 셀 적재는 스냅숏 복원이 다시 세운 자리에서 다시 정한다.
        /** @brief 서브시스템 이름입니다(씬 범위의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "SceneStreaming", MemoryTag::Scene );
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();

        /** @brief 하위 레벨 하나의 셀 격자입니다(`addSubLevel`). */
        struct SubLevelDesc
        {
            string                               _name;
            string                               _contentPath;       ///< 셀 내용이 든 쿠킹본
            SceneSettings                        _settings;          ///< 그 씬의 월드 설정(격자 · 반경 · 예산)
            vector<SceneDocument::StreamingCell> _listCell;          ///< 문서 그대로의 셀(멤버 id 로 옮기는 것은 `Grid::beginSubLevel` 이 한다)
            float3                               _placement{};       ///< 놓은 자리(절대)
            float32                              _timeScale{ 1.0f }; ///< 따라잡기 배속
            uint64                               _anchorFileID{ 0 };
            uint64                               _anchorObjectID{ 0 };
        };
        /** @brief 세이브에 싣는 조각 하나의 상태입니다(`Grid::captureSaveState` · `readSaveState`). 문서 내용 그대로인 조각은 싣지 않습니다. */
        struct SW_API SavedCell
        {
            StreamingCellCoord                    _cell{};
            vector<string>                        _listDataLayer;
            vector<SceneDocument::GameObjectNode> _listNode;        ///< 떠 둔 상태(`_bContentHeld` 일 때만 뜻이 있다)
            vector<SceneDocument::GameObjectNode> _listArrivedNode; ///< 다른 셀에서 들어와 아직 짓지 않은 씬 오브젝트
            bool                                  _bContentHeld{ false };
            bool                                  _bLoaded{ false }; ///< 찍을 때 올라 있었다 — 복원이 다음 갱신을 기다리지 않고 짓는다(`instantiateRestoredCells`)
            Duration                              _awayTime{};       ///< 찍을 때 상태를 뜬 채 내려가 있던 세계 시간

            void serializeState( StateIO& io );
        };
        /** @brief 세이브의 스트리밍 몫입니다. 바이트 하나를 다 차지한다(읽기 끝에 남은 바이트가 없어야 한다). */
        struct SW_API SaveState
        {
            vector<SavedCell> _listCell;

            /** @brief 셀 목록만 쓰고 읽습니다(하위 레벨 세이브가 제 칸 안에 싣는다). */
            void serializeCells( StateIO& io );

            SW_DECLARE_STATE_IO();
        };
        /** @brief `SaveState` 를 쓴 바이트를 풉니다(검증 — 씬을 건드리지 않는다). 잘렸거나 목적 값이 틀리면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool readSaveState( const uint8* pData, size_t size, SaveState& outState );

        /** @brief 로드 큐의 한 줄입니다(`Grid::collectLoadQueue`). */
        struct LoadQueueEntry
        {
            StreamingCellCoord _cell{};
            vector<string>     _listDataLayer;
            float32            _distance{ 0.0f }; ///< 가장 가까운 원점까지 조각 경계의 거리(m)
            Priority           _priority{ Priority::Lowest };
            StreamingCellState _state{ StreamingCellState::Unloaded }; ///< Unloaded · Loading · Ready · Building 가운데 하나
        };

        class SW_API Grid;

        /** @brief @p manager 의 스트리밍 서비스를 만듭니다(서비스 레지스트리가 매니저마다 부른다). 셀을 받기 전에는 아무것도 하지 않습니다. */
        explicit SceneStreamingSubsystem( GameObjectManager& manager );
        ~SceneStreamingSubsystem() override;

        SceneStreamingSubsystem( const SceneStreamingSubsystem& )            = delete;
        SceneStreamingSubsystem& operator=( const SceneStreamingSubsystem& ) = delete;

        /** @brief 씬 @p scene 의 셀을 호스트 격자에 받습니다(`Grid::begin`). 지난 셀과 하위 레벨 격자는 먼저 버립니다. */
        [[nodiscard]] bool beginScene( Scene& scene, const SceneSettings& settings, const vector<SceneDocument::StreamingCell>& listCell, string_view contentPath, uint64 maxFileCellFileID );
        /** @brief 셀을 모두 버립니다. 올라 있는 셀의 오브젝트도 내립니다. 하위 레벨 격자도 함께 버립니다. */
        void endScene();
        /** @brief 하위 레벨의 격자를 더합니다. 앵커와 상시 멤버가 선 뒤에 부릅니다. 설정 · 셀이 틀리면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool addSubLevel( Scene& scene, SubLevelDesc desc );
        /** @brief 하위 레벨의 격자를 뺍니다(올라 있는 셀의 오브젝트도 내린다). 없으면 할 일이 없습니다. */
        void removeSubLevel( string_view name );
        /** @brief 하위 레벨 격자를 오브젝트를 건드리지 않고 모두 버립니다 — 오브젝트를 부르는 쪽이 갈아 끼웠을 때(스냅숏 복원). */
        void clearSubLevelGrids();
        /** @brief 바탕 씬의 격자입니다. 셀을 받지 않은 씬에도 있다(`Grid::isStreaming` 이 false). */
        Grid&       getHostGrid() { return *_listGrid.front(); }
        const Grid& getHostGrid() const { return *_listGrid.front(); }
        /** @brief 하위 레벨의 격자입니다. 없으면 nullptr 입니다. */
        Grid* findSubLevelGrid( string_view name );
        /** @brief 올리고 내릴 셀이 어디든 있으면 true 입니다(셀을 받았거나 하위 레벨 격자가 있다) — 원점을 넣는 쪽 · 바닥을 쥐는 쪽이 봅니다. */
        bool hasStreamingCells() const;

        /** @brief 셀을 올리고 내립니다(파일 머리말의 갱신). */
        void update( GameSeconds deltaTime ) override;
        /**
         * @brief 매니저가 오브젝트를 비웠습니다(세이브 복원). 조각을 문서 내용으로 되돌리고 월드는 놓지 않습니다 — 다음 갱신이 원점 둘레를 다시 짓고, 복원은 그 전에 세이브의 상태를 얹는다(`Grid::applySaveState`).
         * @details 씬을 내릴 때는 씬이 먼저 `endScene` 을 부른다 — 매니저 소멸의 비우기에서는 받은 월드가 없다.
         */
        void onSceneCleared() override;
        /** @brief 짓던 셀을 버리고 내린 셀로 되돌립니다 — 숨긴 오브젝트 · 배치가 내려가는 모듈 형식을 들 수 있다. 다음 갱신이 다시 읽고 짓는다. */
        void onModuleUnloading( string_view moduleName ) override;

        /**
         * @brief 이번 프레임의 카메라 원점들입니다(화면 뷰마다 하나, 씬의 로컬 자리 — 월드 원점을 더해 절대로 든다). 바깥 원점(`setExternalSources`)을 쓰는 동안에는 무시합니다.
         * @return 자리가 유한하지 않으면 오류를 남기고 false 이며 지난 카메라 원점을 그대로 둡니다(`StreamingSource::validate`).
         */
        [[nodiscard]] bool setCameraSources( span<const float3> listPosition );
        /**
         * @brief 원점 목록(반경 · 우선순위가 원점마다 다르다)을 바깥(게임 · 서버 — 접속자마다)이 정합니다. 부른 뒤로는 카메라 원점을 쓰지 않습니다. 빈 목록이면 아무 셀도 원하지 않습니다.
         * @details 올리는 셀은 원점 반경의 합집합이다. 반경이 커도 한 프레임의 일은 받은 셀 수를 넘지 않는다(`Grid::update` 가 범위 셀과 받은 셀 중 적은 쪽을 훑는다).
         * @return 위치(X · Z)나 반경이 유한하지 않거나 반경이 음수인 원점이 있으면 오류를 남기고 false 이며 지난 원점을 그대로 둡니다(값을 맞춰 넣지 않는다).
         */
        [[nodiscard]] bool setExternalSources( span<const StreamingSource> listSource );
        /** @brief 바깥 원점을 쓰는 중이면 true 입니다. */
        bool usesExternalSources() const { return _bExternalSources; }
        /**
         * @brief 열렸거나 곧 열릴 링크의 출구입니다(`SceneLinkSubsystem` 이 프레임마다 넣는다, 언리얼 World Partition 의 스트리밍 소스 컴포넌트 자리). 카메라 · 바깥 원점과 함께 씁니다.
         * @return 위치나 반경이 틀린 원점이 있으면 오류를 남기고 false 이며 지난 링크 원점을 둡니다.
         */
        [[nodiscard]] bool setLinkSources( span<const StreamingSource> listSource );

        /** @brief 소속 표에서 뺀 오브젝트 @p objectID 를 셀 @p part 의 목록에서도 뺍니다 — 셀을 내려도 남습니다(`Scene::releaseFromParts`). */
        void releaseObject( const Scene::Part& part, uint64 objectID );
        /** @brief 어느 격자든 월드 자리 @p position 의 바닥이 없으면 true 입니다(`Grid::isFloorMissing`). 물리(`ScenePhysicsSubsystem`)가 동적 바디를 쥘지 묻는다. */
        bool isFloorMissing( const float3& position ) const;
        /**
         * @brief `isFloorMissing` 의 답이 바뀔 수 있을 때마다 바뀌는 번호입니다 — 조각이 오르내리거나 실패하고, 켜진 레이어가 바뀌고, 조각을 다시 짓고, 격자가 더해지거나 빠진다.
         * @details 번호가 그대로면 움직이지 않은 자리의 답도 그대로다 — 물리(`ScenePhysicsSubsystem`)가 움직인 것만 다시 묻는다. 스트리밍하지 않으면 쓰지 않는다.
         */
        uint64 getFloorSerial() const;
        /** @brief 셀(하위 레벨 격자의 것 포함)이 오르거나(다 지어 드러남) 내려갈 때마다 오르는 번호입니다. 셀 구역의 입력을 따라 다시 재는 쪽(내비메시 타일)이 본다. */
        uint64 getChangeSerial() const { return _changeSerial; }
        /** @brief 번호 @p serial 뒤에 오르내린 조각(하위 레벨 격자의 것 포함)의 경계(절대)를 @p outListBounds 에 채웁니다(비우고 채운다, 조각마다 한 번). */
        void collectBoundsChangedSince( uint64 serial, vector<StreamingCellBounds>& outListBounds ) const;

    private:
        /** @brief 하위 레벨의 격자들입니다(호스트 뺀 것, 더한 순서). */
        span<const unique_ptr<Grid>> getSubLevelGrids() const { return span<const unique_ptr<Grid>>( _listGrid.data() + 1, _listGrid.size() - 1 ); }
        /** @brief 하위 레벨의 격자를 목록에서 모두 뺍니다. 셀은 부르는 쪽이 이미 내렸거나 놓았다. */
        void removeSubLevelGrids();
        /** @brief 지금 원점 목록을 격자 @p grid 에 넘깁니다. */
        void feedSources( Grid& grid ) const;

    private:
        GameObjectManager*       _pManager;             ///< 이 서비스의 매니저(빌림)
        vector<unique_ptr<Grid>> _listGrid;             ///< 0 번은 바탕 씬(늘 있다), 그 뒤는 하위 레벨을 더한 순서
        vector<StreamingSource>  _listExternalSource;   ///< `setExternalSources`
        vector<StreamingSource>  _listCameraSource;     ///< `setCameraSources`. 화면 뷰마다 하나, 반경은 받는 격자가 제 로딩 반경으로 둔다
        vector<StreamingSource>  _listLinkSource;       ///< `setLinkSources`
        uint64                   _removedFloorSerial;   ///< 뺀 격자들의 바닥 번호 합(`getFloorSerial` 이 줄지 않게)
        uint64                   _changeSerial;         ///< 셀이 오르내린 번호(`getChangeSerial`). 월드를 바꿔도 되돌리지 않는다 — 보는 쪽의 마지막 번호가 늘 지금 이하다
        uint8                    _bExternalSources : 1; ///< 바깥 원점을 쓴다
    };

    /**
     * @class SceneStreamingSubsystem::Grid
     * @brief 셀 격자 하나 — 셀 표 · 원점 · 조각의 단계 전이입니다. 바탕 씬이나 하위 레벨 하나의 것이다(파일 머리말의 격자).
     */
    class SW_API SceneStreamingSubsystem::Grid
    {
    public:
        /** @brief 빈 격자입니다. 조각이 오르내릴 때마다 @p changeSerial 을 올립니다(모든 격자가 한 번호를 쓴다). */
        Grid( GameObjectManager& manager, uint64& changeSerial );

        Grid( const Grid& )            = delete;
        Grid& operator=( const Grid& ) = delete;

        /**
         * @brief 씬 @p scene 의 셀을 받습니다. 받은 셀은 모두 내려가 있고, 다음 갱신부터 원점 둘레를 올립니다. 빈 격자에만 부릅니다.
         * @param contentPath 셀 내용이 든 쿠킹본의 에셋 id 입니다(`SceneDocument::_sourcePath`). 내용이 메모리에 있는 셀만 받으면 쓰지 않습니다.
         * @param maxFileCellFileID 파일에 남은(색인만 읽은) 셀 씬 오브젝트의 가장 큰 파일 id 입니다(`SceneDocument::_maxCellFileID`).
         * @return 설정이 스트리밍하지 않거나 격자를 만들 수 없거나 같은 셀이 두 번 있거나 파일 내용을 읽을 쿠킹본이 없거나 셀이 선언하지 않은 데이터 레이어에 붙었으면 오류를 남기고 false 입니다(셀을 받지 않는다).
         */
        [[nodiscard]] bool begin( Scene& scene, const SceneSettings& settings, const vector<SceneDocument::StreamingCell>& listCell, string_view contentPath, uint64 maxFileCellFileID );
        /** @brief 하위 레벨의 셀을 멤버의 파일 id · 이름으로 옮겨 받습니다(`begin`). */
        [[nodiscard]] bool beginSubLevel( Scene& scene, SubLevelDesc desc );
        /** @brief 셀을 모두 버립니다. 올라 있는 셀의 오브젝트도 내립니다. */
        void end();
        /** @brief 매니저가 오브젝트를 비웠습니다. 걸린 읽기를 거두고 조각을 문서 내용으로 되돌립니다. 월드는 놓지 않습니다. */
        void onSceneCleared();
        /** @brief 짓던 조각을 버리고 내린 조각으로 되돌립니다. 조각이 미리 읽어 붙든 에셋도 놓습니다. */
        void abandonBuildingCells();
        /** @brief 셀을 올리고 내립니다(파일 머리말의 갱신). */
        void update();
        /**
         * @brief 원점 목록을 이 격자의 자리만큼 옮겨 받습니다. @p listViewer 뒤에 @p listLink 를 잇습니다.
         * @param bGridRadius @p listViewer 의 반경을 이 격자의 로딩 반경으로 둡니다(카메라 원점).
         */
        void setSources( const vector<StreamingSource>& listViewer, bool bGridRadius, const vector<StreamingSource>& listLink );

        /**
         * @brief 조각마다 문서 내용에서 달라진 상태를 @p outState 에 채웁니다(비우고 채운다). 올라 있는 조각은 지금 떠서 쓴다(목적 `Snapshot`). 스트리밍하지 않으면 빈 목록입니다.
         * @details 씬 오브젝트의 읽을 목적(`GameObjectNode::_statePurpose`)도 씬 오브젝트마다 싣는다 — 쿠킹 내용은 저작, 떠 둔 것은 스냅숏이다.
         *          바이트로는 세이브 봉투의 씬 몫이 제 선언 안에서 쓴다(`StateIO`).
         * @return 올라 있는 조각의 컴포넌트 상태를 모두 떴으면 true 입니다. 못 떴으면 false 이고 @p outState 는 비어 있다 — 일부만 뜬 상태를 내지 않는다.
         */
        [[nodiscard]] bool captureSaveState( SaveState& outState ) const;
        /** @brief 세이브의 상태를 조각에 얹습니다(없는 조각은 만든다). 매니저를 비운 뒤(`onSceneCleared` — 조각이 문서 내용으로 돌아왔다) 부릅니다. 올라 있는 조각은 먼저 상태 없이 내립니다. */
        void applySaveState( SaveState state );
        /**
         * @brief `applySaveState` 가 받은 조각 가운데 찍을 때 올라 있던 것(`SavedCell::_bLoaded`, 켜진 레이어)을 예산 없이 지금 짓습니다. 짓고 나면 목록을 비웁니다.
         * @details 세이브 · 리플레이 키 복원이 씬 섹션 오브젝트를 세운 뒤 부른다. 다음 갱신에 맡기면 셀이 프레임 끝에 서서 그 앞의 물리 스텝이 셀 바디 없이 돈다.
         *          조각 차례로 지어 같은 좌표의 앞 조각이 먼저 선다. 카메라 원점이 다시 서면 다음 갱신이 반경 밖 조각을 상태를 떠 내린다.
         */
        void instantiateRestoredCells();
        /** @brief 소속 표에서 뺀 오브젝트 @p objectID 를 조각 @p slotIndex 의 목록에서도 뺍니다. */
        void releaseObject( uint32 slotIndex, uint64 objectID );
        /**
         * @brief 월드 자리 @p position 의 셀에 있거나 경계가 그 자리를 덮는 문서의 조각(켜진 레이어)이 올라 있지 않으면 true 입니다 — 바닥이 없다(읽는 중 · 짓는 중 포함, 실패한 조각 제외).
         * @details 스트리밍하지 않으면 false 입니다.
         */
        bool isFloorMissing( const float3& position ) const;
        /** @brief 조각의 완료 여부(`isSlotUnfinished`)가 바뀐 번호입니다. */
        uint64 getFloorSerial() const { return _floorSerial; }

        /** @brief 하위 레벨의 이름입니다. 바탕 씬의 격자면 빈 글입니다. */
        const string& getName() const { return _name; }
        /** @brief 하위 레벨의 앵커 오브젝트 id 입니다. 바탕 씬의 격자면 0 입니다(`Scene::Part::_anchorObjectID` 가 격자를 가리는 값). */
        uint64 getAnchorObjectID() const { return _anchorObjectID; }
        /** @brief 셀을 받았으면 true 입니다. */
        bool isStreaming() const { return _pScene != nullptr; }
        /** @brief 받은 셀 수입니다. */
        uint32 getCellCount() const { return static_cast<uint32>( _listCell.size() ); }
        /** @brief 올라 있는 셀 수입니다. */
        uint32 getLoadedCellCount() const;
        /** @brief 내용을 읽는 중인 셀 수입니다(취소한 읽기는 세지 않는다). */
        uint32 getLoadingCellCount() const;
        /** @brief 셀 @p cell 이 올라 있으면 true 입니다. 받지 않은 셀이면 false 입니다. */
        bool isCellLoaded( const StreamingCellCoord& cell ) const;
        /**
         * @brief 셀 @p cell 의 스트리밍이 끝났으면 true 입니다 — 그 좌표의 문서 조각(`_bFromDocument`) 가운데 레이어가 켜진 것이 모두 올랐거나 실패했습니다(언리얼 `IsStreamingCompleted` 자리).
         * @details 클라이언트 복제 보류(`MMOSceneClientWorld`)와 물리의 바닥 쥐기(`isFloorMissing` — 그 자리를 덮는 이웃 조각까지)가 같은 판정(`isSlotUnfinished`)을 본다.
         *          씬 오브젝트가 없는 셀(조각 없음) · 옮겨 온 오브젝트를 받으려 만든 조각만 있는 셀 · 스트리밍하지 않는 씬은 기다릴 것이 없어 true 다.
         */
        bool isCellStreamingCompleted( const StreamingCellCoord& cell ) const;
        /** @brief 받은 셀 격자입니다. `isStreaming` 이 false 이면 쓰지 않습니다. */
        const StreamingCellGrid& getCellGrid() const { return _cellGrid; }
        /**
         * @brief 지금 원점 목록입니다(바깥 원점 또는 화면 뷰의 카메라 원점에 링크 원점을 더한 것, 이 격자의 절대 좌표).
         * @details 같은 반경으로 따라 올리는 것(내비메시 타일 — `SceneNavigationSubsystem`)도 바탕 씬의 이것을 본다.
         */
        span<const StreamingSource> getActiveSources() const;
        /** @brief 이 거리 안에 닿는 것을 올립니다(월드 설정의 로딩 반경). `isStreaming` 이 false 이면 쓰지 않습니다. */
        float32 getLoadingRadius() const { return _settings._cellGrid._loadingRadius; }
        /** @brief 원점마다 (그 원점 반경 + 이 여유)보다 멀면 내립니다(`StreamingSource::_loadingRadius` 가 원점마다 다를 때). */
        float32 getUnloadMargin() const { return _settings._unloadMargin; }
        /** @brief 번호 @p serial 뒤에 오르내린 조각의 경계를 바탕 씬의 절대 좌표로 @p outListBounds 뒤에 더합니다(조각마다 한 번). */
        void appendBoundsChangedSince( uint64 serial, vector<StreamingCellBounds>& outListBounds ) const;
        /**
         * @brief 번호 @p serial 뒤에 올라 지금도 올라 있는 조각의 셀 키(좌표 x · z 를 32 비트씩 묶은 값)를 @p outListCellKey 에 채웁니다(비우고 채운다, 조각 순서).
         * @details 리플레이 기록(`ReplaySubsystem`)이 도착 트랙의 id 로 쓴다. 번호가 그대로면(`getChangeSerial`) 부르지 않아도 된다.
         */
        void collectLoadedCellKeysSince( uint64 serial, vector<uint64>& outListCellKey ) const;

        /**
         * @brief 씬의 로컬 자리 @p position 의 스트리밍 우선순위입니다 — 그 자리 셀을 반경으로 덮는 원점 가운데 가장 급한 것(셀 읽기 차례와 같은 값)이고, 덮는 원점이 없으면 `Lowest` 입니다.
         * @details 텍스처 밉 스트리밍(`TextureStreamingSubsystem`)이 메시 자리로 묻는다. 스트리밍하지 않으면 모두 `Normal` 입니다. 읽기만 하므로 원점을 바꾸지 않는 단계의 워커에서 불러도 된다.
         */
        Priority computePriorityAt( const float3& position ) const;
        /**
         * @brief 지난 갱신에서 원점 반경 안이라 올리려는 조각 가운데 아직 오르지 않은 것을 줄 차례(우선순위 → 거리)로 @p outListEntry 에 채웁니다(비우고 채운다).
         * @details 다 지었거나 실패한 조각 · 그 뒤 레이어가 꺼진 조각은 뺀다. 갱신이 쓰는 줄을 그대로 읽으므로 따로 재지 않는다.
         */
        void collectLoadQueue( vector<LoadQueueEntry>& outListEntry ) const;

    private:
        using CellState = StreamingCellState;

        /** @brief 워커와 나누는 읽기 결과입니다. 워커가 씬 오브젝트를 채운 뒤 단계를 올리고, 게임 스레드는 단계를 본 뒤에만 씬 오브젝트를 가져간다. */
        using CellContentRead = AsyncLoadResult<vector<SceneDocument::GameObjectNode>>;

        /** @brief 셀 하나 — 색인(좌표 · 레이어 · 쿠킹본 구간), 짓기를 기다리거나 떠 둔 씬 오브젝트, 올라 있으면 지은 오브젝트 id 목록입니다. */
        struct CellSlot
        {
            StreamingCellCoord                    _cell{};
            vector<string>                        _listDataLayer;      ///< 이 조각의 데이터 레이어. 모두 켜졌을 때 오른다
            uint64                                _contentOffset{ 0 }; ///< 쿠킹본 안 내용의 시작 바이트(`SceneDocument::StreamingCell`)
            uint64                                _contentSize{ 0 };   ///< 내용의 바이트 수. 0 이면 내용이 처음부터 메모리에 있다
            vector<SceneDocument::GameObjectNode> _listNode;           ///< 지을 씬 오브젝트 — 읽어 온 내용, 떠 둔 상태, 또는 메모리 문서의 내용
            shared_ptr<CellContentRead>           _pRead;              ///< 읽는 중인 결과(`Loading` 일 때만)
            shared_ptr<Scene::CellBuild>          _pBuild;             ///< 짓는 중인 진행(`Building` 일 때만). `_listNode` 를 가리킨다 — 짓는 동안 `_listNode` 를 바꾸지 않는다
            AsyncReadHandle                       _readHandle;         ///< 읽기 요청(취소 · 결정적 실행의 기다림). 결과와 따로 든다 — 요청의 완료 콜백이 결과를 쥐어 결과가 요청을 쥐면 고리가 된다
            vector<SceneDocument::GameObjectNode> _listArrivedNode;    ///< 다른 셀에서 들어온 씬 오브젝트(떠 둔 상태) — 다음 짓기에서 내용 뒤에 붙여 같은 배치로 짓는다
            vector<uint64>                        _listObjectID;       ///< 든 오브젝트(지은 씬 오브젝트 · 옮겨 온 오브젝트, 씬 오브젝트마다 하나, 부품 제외). 내릴 때 자식까지 지운다
            uint64                                _hlodFileID{ 0 };    ///< 이 조각의 HLOD 대리 씬 오브젝트(늘 올라 있음)의 파일 id — 0 이면 대리가 없다(`SceneDocument::StreamingCell::_hlodFileID`)
            uint64                                _hlodObjectID{ 0 };  ///< 풀어 둔 대리 오브젝트 id(`resolveHLODObject` 만 쓴다) — 0 이거나 그 오브젝트가 사라졌으면 파일 id 로 다시 푼다
            CellState                             _state{ CellState::Unloaded };
            StreamingCellBounds                   _bounds{};                                       ///< 셀 사각형 + 내용 경계(절대) — 올리기 · 내리기를 이것으로 잰다
            uint32                                _slotIndex{ 0 };                                 ///< 자기 번호(`_listCell`)
            uint64                                _changeSerial{ 0 };                              ///< 마지막으로 오르거나 내려간 때의 `SceneStreamingSubsystem::_changeSerial`
            uint32                                _activeIndex{ constant::InvalidIndex::kUint32 }; ///< `_listActive` 안 자리(없으면 무효 — `setSlotState` 만 쓴다)
            bool                                  _bContentHeld{ SW_FALSE };                       ///< `_listNode` 를 짓고 나서도 든다(메모리 문서의 셀 · 떠 둔 상태) — 아니면 지은 뒤 버리고 다시 올릴 때 다시 읽는다
            bool                                  _bFromDocument{ SW_FALSE };                      ///< 문서(쿠킹본)의 조각이다 — 바닥이 될 정적 바디가 있을 수 있다. 옮겨 온 오브젝트를 받으려 만든 조각은 아니다

            /** @brief 상태를 뜨고 내려간 때의 세계 시계 때입니다. 다시 지으면 그 차이만큼 따라잡습니다(`ITimeCatchUp`). */
            optional<Duration> _heldSince{};
            /** @brief 짓기 앞의 미리 읽기입니다. 내린 뒤에도 붙들어 다시 올릴 때 다시 읽지 않습니다. */
            SceneContentPreload _preload;

            /** @brief 올랐거나 짓지 못해 더 나아가지 않는 단계면 true 입니다(바닥 쥐기 · 보류 판정의 끝남). */
            bool isDone() const { return _state == CellState::Loaded || _state == CellState::Failed; }
            /** @brief 들지 않는 내용(파일에서 읽은 것)을 버립니다. 다시 올리면 다시 읽는다(색인만 상주). */
            void releaseFileContent()
            {
                if ( _bContentHeld )
                    return;
                _listNode.clear();
                _listNode.shrink_to_fit();
            }
        };

        /** @brief 번호의 조각입니다(`_listCell` 은 조각을 따로 들어, 조각을 더해도 짓는 중인 조각의 주소가 흔들리지 않는다 — `Scene::CellBuild` 가 `_listNode` 를 가리킨다). */
        CellSlot&       getSlot( uint32 slotIndex ) { return *_listCell[slotIndex]; }
        const CellSlot& getSlot( uint32 slotIndex ) const { return *_listCell[slotIndex]; }
        /** @brief 조각의 단계를 바꿉니다 — 활성 목록(`_listActive`)과 HLOD 다시 맞출 목록(`_listHLODDirty`)이 따라온다. 단계를 쓰는 길은 이것 하나다. */
        void setSlotState( CellSlot& slot, CellState state );
        /** @brief 조각과 그 표 · 목록을 모두 비웁니다(오브젝트 · 읽기는 부르는 쪽이 이미 놓았다). */
        void clearSlots();
        /** @brief 빈 조각을 목록 끝에 더하고 좌표 표에 올립니다(경계는 셀 사각형). */
        CellSlot& addSlot( const StreamingCellCoord& cell, const vector<string>& listDataLayer );
        /** @brief 문서의 조각이고 레이어가 켜졌는데 아직 오르지도 실패하지도 않았으면 true 입니다(바닥 쥐기 · 복제 보류의 판정). */
        bool isSlotUnfinished( const CellSlot& slot ) const;
        /** @brief 문서의 셀(`_listSourceCell`)로 조각을 처음 상태로 다시 만듭니다. 오브젝트 · 읽기는 부르는 쪽이 이미 놓았다. */
        void resetCells();
        /** @brief 셀이 오르내렸다 — 새 `SceneStreamingSubsystem::getChangeSerial` 번호를 냅니다. */
        uint64 takeChangeSerial() { return ++*_pChangeSerial; }
        /** @brief 좌표 @p cell · 레이어 집합 @p listDataLayer 의 조각 번호입니다. 없으면 빈 조각(떠 둔 상태가 빈 목록)을 그 좌표의 끝 조각으로 만듭니다. */
        uint32 getOrCreateSlot( const StreamingCellCoord& cell, const vector<string>& listDataLayer );
        /** @brief 씬의 로컬 자리 @p local 을 절대 자리로 옮깁니다(+ 월드 원점, `Scene::getWorldOrigin`). 격자 · 원점 · 셀 판정은 절대 좌표다(쿠킹본 · 서버와 같다). */
        float3 toAbsolute( const float3& local ) const;
        /** @brief 오브젝트의 셀입니다 — 쿠커와 같이 primary 씬 컴포넌트의 월드 자리(절대)입니다. 씬 컴포넌트가 없으면 false 입니다. */
        bool tryComputeObjectCell( const GameObject& object, StreamingCellCoord& outCell ) const;
        /**
         * @brief 셀을 내리는 프레임에 루트 오브젝트의 소속을 지금 자리로 다시 정합니다(파일 머리말의 셀 경계). @p listUnloading 은 이번에 내릴 조각입니다.
         * @details 셀이 든 오브젝트가 다른 셀 자리에 있으면 옮기고, 어느 셀에도 들지 않은 런타임 스폰이 반경 밖이면 그 자리 셀에 넣는다.
         */
        void regroupObjects( const vector<uint32>& listUnloading );
        /**
         * @brief 루트 @p rootObjectID 와 그 자손 씬 오브젝트(@p fromIndex 조각에 든 것)를 좌표 @p cell 의 조각(@p listDataLayer)으로 옮깁니다. @p fromIndex 가 `kNoSlot` 이면 셀에 들지 않은 런타임 스폰입니다.
         * @param bFromUnloading 주인 조각이 이번에 내린다 — 옮길 조각이 반경 안인데 아직 오르지 않았어도 떠서 넘긴다.
         */
        void moveObjectGroup( uint64 rootObjectID, uint32 fromIndex, const StreamingCellCoord& cell, const vector<string>& listDataLayer, bool bFromUnloading );
        /** @brief 올릴 셀의 정렬 키 — 덮는 원점의 가장 급한 우선순위, 가장 가까운 원점 거리 제곱, 셀 인덱스(결정적 끝 비교)입니다. */
        struct LoadOrderKey
        {
            Priority _priority{ Priority::Lowest };
            float32  _distanceSquared{ 0.0f };
            uint32   _slotIndex{ 0 };
        };

        /** @brief 이 격자의 조각 @p slotIndex 를 가리키는 소속입니다. */
        Scene::Part makePart( uint32 slotIndex ) const { return Scene::Part{ _anchorObjectID, slotIndex, Scene::PartType::Cell }; }
        /** @brief 셀 좌표의 표 키입니다. */
        static uint64 makeCellKey( const StreamingCellCoord& cell );
        /** @brief 원점들 중 가장 가까운 것까지 경계 @p bounds 의 거리 제곱입니다. 원점이 없으면 가장 큰 값입니다. */
        float32 computeNearestSourceDistanceSquared( const StreamingCellBounds& bounds ) const;
        /** @brief 경계 @p bounds 가 원점 @p source 의 반경에 닿으면 true 입니다. */
        static bool isInSource( const StreamingCellBounds& bounds, const StreamingSource& source );
        /** @brief 경계 @p bounds 에 반경이 닿는 원점 가운데 가장 급한 우선순위입니다. 닿는 원점이 없으면 `Lowest` 입니다. */
        Priority computeBoundsPriority( const StreamingCellBounds& bounds ) const;
        /** @brief 어느 원점이든 (그 원점 반경 + @p margin) 안에 경계 @p bounds 가 닿으면 true 입니다. */
        bool isWithinSources( const StreamingCellBounds& bounds, float32 margin ) const;
        /** @brief 셀 내용의 비동기 읽기를 겁니다(`Unloaded` → `Loading`). 걸지 못하면 오류를 남기고 `Failed` 입니다. */
        void requestCellContent( CellSlot& slot );
        /** @brief 읽기가 끝났으면 거둡니다(`Loading` → `Ready` · `Failed`). 끝나지 않았으면 그대로입니다. */
        void collectCellContent( CellSlot& slot );
        /**
         * @brief 셀을 이어 짓습니다(`Ready` → `Building` → `Loaded`). @p budget 이 다 차면 멈추고 false 입니다(다음 프레임에 잇는다). @p bForceProgress 면 씬 오브젝트 하나는 짓습니다.
         * @details 실패하면 오류를 남기고 지은 것을 내린 뒤 `Failed` 입니다(그때도 true — 이 셀은 끝났다).
         */
        [[nodiscard]] bool instantiateCell( uint32 slotIndex, const FrameTimeBudget& budget, bool bForceProgress );
        /** @brief 셀을 내립니다 — 읽기는 취소하고, 든 오브젝트는 @p bKeepState 면 상태를 떠 둔 뒤 지웁니다(`Unloaded`). */
        void unloadCell( CellSlot& slot, bool bKeepState );
        /** @brief 내용이 온 셀이 쓸 프리팹의 미리 읽기를 가까운 순으로 한 셀씩 진행합니다. */
        void advancePreload();
        /**
         * @brief 올릴 셀 줄(`_listScratchLoad`)을 시간 예산 안에서 씬 오브젝트 단위로 짓습니다(파일 머리말의 갱신 3). 예산에 닿으면 남은 셀은 다음 프레임에 잇습니다.
         * @param bWaitPreload 셀이 쓸 프리팹을 다 읽을 때까지 그 셀을 짓지 않습니다.
         */
        void instantiateQueuedCells( bool bWaitPreload );
        /** @brief 단계가 바뀐 조각 · 레이어가 있는 조각의 HLOD 대리를 조각이 올라 있지 않을 때만 켭니다(바뀐 것만 `GameObject::setActive`). */
        void updateHLODVisibility();
        /**
         * @brief 조각의 HLOD 대리 오브젝트입니다 — 풀어 둔 id(`CellSlot::_hlodObjectID`)를 쓰고, 없거나 사라졌으면(레이어를 껐다 켬 · 세이브 복원) 파일 id 로 한 번 다시 풀어 듭니다.
         * @details 대리가 없거나(파일 id 0) 레이어가 꺼져 대리가 없으면 nullptr 이고 풀지 않는다 — 파일 id 찾기는 대리가 다시 설 때만 돈다.
         */
        GameObject* resolveHLODObject( CellSlot& slot );
        /** @brief 조각의 데이터 레이어가 모두 켜져 있으면 true 입니다. */
        bool isEverySlotLayerActive( const CellSlot& slot ) const;
        /** @brief 같은 좌표에서 @p slotIndex 앞의 조각 가운데 켜진 것이 모두 지어졌으면(또는 실패했으면) true 입니다 — 뒤 조각은 앞 조각을 가리킬 수 있다. */
        bool isEveryEarlierSlotBuilt( uint32 slotIndex ) const;

    private:
        /** @brief 셀에 들지 않았다는 조각 번호입니다(`moveObjectGroup`). */
        static constexpr uint32 kNoSlot = constant::InvalidIndex::kUint32;

        GameObjectManager*                    _pManager;      ///< 이 서비스의 매니저(빌림)
        uint64*                               _pChangeSerial; ///< 셀이 오르내린 번호(`SceneStreamingSubsystem::_changeSerial`, 빌림) — 모든 격자가 함께 올린다
        Scene*                                _pScene;        ///< 셀을 받은 씬(빌림). nullptr 이면 스트리밍하지 않는다
        SceneSettings                         _settings;
        string                                _contentPath; ///< 셀 내용이 든 쿠킹본의 에셋 id
        StreamingCellGrid                     _cellGrid;
        vector<SceneDocument::StreamingCell>  _listSourceCell;     ///< 받은 문서의 셀(쿠킹본은 색인만) — 복원이 조각을 처음 상태로 되돌린다(`resetCells`)
        vector<unique_ptr<CellSlot>>          _listCell;           ///< 문서의 조각(문서 순서) 뒤에 옮겨 온 오브젝트를 받으려 만든 조각
        unordered_map<uint64, vector<uint32>> _mapCellIndex;       ///< `makeCellKey` → 그 좌표의 조각들(`_listCell` 인덱스, 문서 순서)
        unordered_map<uint64, vector<uint32>> _mapCoverIndex;      ///< `makeCellKey` → 다른 셀의 조각인데 경계가 그 좌표를 덮는 것들(문서의 조각만)
        vector<uint32>                        _listActive;         ///< 올라 있거나 올리는 중인 조각(`setSlotState` 가 맞춘다, 차례 없음)
        vector<uint32>                        _listHLODDirty;      ///< 대리를 다시 맞출 조각(올랐거나 내려갔다 · 대리가 아직 서지 않았다)
        vector<uint32>                        _listLayeredHLOD;    ///< 레이어가 있고 대리가 있는 조각 — 레이어를 껐다 켜면 대리가 다시 서므로 프레임마다 본다
        vector<StreamingSource>               _listActiveSource;   ///< `setSources`
        uint64                                _floorSerial;        ///< `getFloorSerial`
        vector<StreamingCellCoord>            _listScratchCell;    ///< 갱신 중 범위 안 셀(프레임마다 다시 쓴다)
        vector<uint32>                        _listScratchLoad;    ///< 갱신 중 범위 안의 올릴 셀 인덱스(가까운 순)
        vector<uint32>                        _listScratchUnload;  ///< 갱신 중 내릴 셀 인덱스
        vector<uint32>                        _listScratchLoading; ///< 갱신 중 읽는 조각의 사본(도는 동안 활성 목록이 바뀐다)
        vector<LoadOrderKey>                  _listScratchLoadKey; ///< 갱신 중 올릴 셀의 정렬 키(셀마다 한 번 잰다)
        vector<uint32>                        _listRestoredSlot;   ///< 세이브에서 찍을 때 올라 있던 조각(`applySaveState` → `instantiateRestoredCells`)

        // 하위 레벨의 격자만 채운다(`beginSubLevel`). 바탕 씬의 격자는 이름 · 앵커가 없고 자리가 0, 배속이 1 이다
        string  _name;
        float3  _placement; ///< 놓은 자리(절대)
        float32 _timeScale; ///< 따라잡기 배속
        uint64  _memberAnchorFileID;
        uint64  _anchorObjectID;
    };
} // namespace sw

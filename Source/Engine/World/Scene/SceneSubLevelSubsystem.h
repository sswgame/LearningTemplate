/**
 * @file SceneSubLevelSubsystem.h
 * @brief 런타임에 다른 씬을 활성 씬에 더하고 빼는 씬 서브시스템입니다(언리얼 `ULevelStreamingDynamic::LoadLevelInstance` · 유니티 `SceneSubsystem.LoadSceneAsync( Additive )` 자리).
 *
 * [모델 — 런타임 씬 인스턴스]
 * 하위 레벨은 씬 파일 안의 씬 인스턴스(`<gameObjectNode scene=…>`)를 실행 중에 놓은 것이다. 월드는 하나(오브젝트 매니저 하나)이고, 더한 씬의 씬 오브젝트는 앵커 오브젝트 아래에 펼친다.
 * - 앵커: 하위 레벨마다 씬 컴포넌트 하나를 가진 오브젝트를 놓은 자리(위치 · 회전)에 세운다. 늘 올라 있음(`GameObject::_bAlwaysLoaded`)이라 스트리밍 셀이 삼키지 않는다.
 * - 파일 id: 앵커는 이름에서 정한 넓은 값(`computeAnchorFileID`)이고 멤버는 내부 파일 id ^ 앵커 범위(`SceneDocument::computeInstanceIDScope`)다 — 파일 안 씬 인스턴스와 같은 규칙이라
 *   부착 · 핸들이 자기 하위 레벨 안에서 이어지고, 같은 씬을 두 번 더해도 겹치지 않는다. 이름이 같으면 프로세스가 달라도 id 가 같다(서버 · 클라이언트가 같은 하위 레벨을 각자 더해도
 *   MMO 정적 씬 오브젝트 `_staticID` · 넷 씬 번호가 맞는다). 앵커 id 는 짓기 앞에 넓은 id 로 알려 씬의 다음 파일 id 셈에서 뺀다(`Scene::recordWideFileID`).
 * - 이름: 멤버는 `<하위 레벨 이름>/<씬 오브젝트 이름>` 이다(씬 인스턴스와 같다).
 *
 * [읽기] 씬 문서는 더하는 순간 워커가 읽어 멤버 노드까지 만든다(언리얼 `LoadLevelInstance` · 유니티 `LoadSceneAsync` · Godot `load_threaded_request` 도 비동기다) — 게임 스레드는 디스크 · 파싱을
 * 기다리지 않는다. 씬이 없거나 받지 않는 씬이면 읽기가 끝난 갱신에 오류와 함께 `Failed` 다(`addSubLevel` 이 막는 것은 이름 · 씬 짝뿐이다). 결정적 실행은 읽기를 그 프레임에 기다린다.
 *
 * [갱신 — `DestroyPost`, 게임 스레드] 더하기 · 빼기는 요청만 받고 다음 갱신이 처리한다(틱 도중 불러도 된다).
 * 1. 빼기: 지은 오브젝트(앵커 · 멤버)를 내린다(`Scene::unloadCell`). 짓는 중이면 짓기를, 읽는 중이면 읽기 결과를 버린다.
 * 2. 짓기: 멤버의 프리팹과 쿠킹 목록의 에셋을 비동기로 다 읽은 뒤(`SceneContentPreload` — 결정적 실행 · 복원은 기다리지 않는다) 앵커를 세우고 멤버를 씬 오브젝트 단위로 짓는다(`Scene::beginCellBuild` · `continueCellBuild` — 스트리밍 셀과 같은 길, 시간 예산은 월드 설정 `_addToWorldBudgetMicroseconds`,
 *    0 이면 한 프레임에 다 짓는다). 다 지은 뒤 한 번에 드러난다.
 *
 * [상태 보존 · 따라잡기] `stashSubLevel` 로 내리면 지금 상태를 떠 두고, 같은 이름 · 씬 · 자리를 다시 더하면 문서 대신 그 상태로 짓는다(언리얼 월드 파티션의 셀 상태 보존 자리).
 * 다 지은 뒤 내려가 있던 세계 시간에 배속을 곱해 `ITimeCatchUp` 에 넘긴다. `removeSubLevel` 은 상태를 버린다. 둘은 세이브에 함께 실린다.
 *
 * [세이브 — 데이터 레이어 묶음과 같은 꼴] 세이브 봉투는 하위 레벨 오브젝트를 씬 섹션에서 빼고(`Scene::PartMembership`) 하위 레벨마다 이름 · 씬 · 자리 · 지금 상태(목적 `Snapshot`)를 싣는다.
 * 복원은 매니저를 비우면(`onSceneCleared`) 하위 레벨을 모두 버리고, 세이브에 실린 것을 그 상태로 다시 세운다(`applySaveState` — 문서를 다시 읽지 않는다. 아직 읽는 중에 저장한 것만 다시 읽는다).
 * 세운 하위 레벨은 복원 자리에서 바로 짓는다(`instantiateRestoredSubLevels` — 다시 읽는 것은 그 읽기를 기다린다).
 *
 * [스트리밍 · 복제] 하위 레벨은 셀에 들지 않는다(앵커가 늘 올라 있고 멤버는 앵커의 자식이다). 더하기 · 빼기는 프로세스마다의 일이다 — 서버의 복제(`NetObjectTableSubsystem` 번호 · MMO 관심 영역)는
 * 게임이 하위 레벨 오브젝트에 번호를 매길 때만 따르고, 클라이언트는 같은 이름으로 같은 하위 레벨을 더한다(언리얼도 스트리밍 레벨 상태를 게임이 클라이언트에 맞춘다).
 *
 * [셀을 나눈 하위 레벨] 상시 노드는 멤버로 짓고, 다 선 뒤 셀을 하위 레벨마다의 격자(`SceneStreamingSubsystem::addSubLevel`)에 넘긴다. 내리기 · 떠 두기 · 세이브가 그 셀 상태를 함께 다룬다.
 * 회전해 놓을 수 없다(격자가 축에 나란하다). shortcut: 스냅숏 복원(`restoreState`)은 셀 격자를 되살리지 않는다 — 에디터 플레이 중 하위 레벨 셀이 필요해지면 캡처에 싣는다.
 *
 * [받지 않는 하위 레벨] 데이터 레이어를 쓰는 씬은 하위 레벨로 받지 않는다(오류).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskArgs.h"
#include "Core/Task/TaskHandle.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneContentPreload.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSettings.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"
#include "Engine/World/Scene/SubLevelSnapshot.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FrameTimeBudget;
    class GameObjectManager;

    /**
     * @class SceneSubLevelSubsystem
     * @brief 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class SW_API SceneSubLevelSubsystem final : public ISceneSubsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 하위 레벨 적재는 스냅숏 복원이 다시 세운다.
        /** @brief 서브시스템 이름입니다(씬 범위의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "SceneSubLevels", MemoryTag::Scene );
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();

        /** @brief @p manager 의 하위 레벨 서비스를 만듭니다(서비스 레지스트리가 매니저마다 부른다). */
        explicit SceneSubLevelSubsystem( GameObjectManager& manager );
        /** @brief 걸린 읽기가 끝나기를 기다립니다(워커가 엔진 서비스를 쓴다). */
        ~SceneSubLevelSubsystem() override;

        SceneSubLevelSubsystem( const SceneSubLevelSubsystem& )            = delete;
        SceneSubLevelSubsystem& operator=( const SceneSubLevelSubsystem& ) = delete;

        using Placement = SubLevelPlacement;
        using State     = SubLevelSnapshot;

        /**
         * @brief 씬 @p scenePath 를 이름 @p name 의 하위 레벨로 @p scene 에 더합니다. 워커가 문서를 읽고, 다 읽은 갱신부터 짓습니다(`tryGetSubLevelState` 로 본다).
         * @details 읽지 못했거나 데이터 레이어를 쓰는 씬이면 읽기가 끝난 갱신에 오류를 남기고 `Failed` 다.
         * @param start 다 읽은 뒤 바로 지을지, `releaseBuild` 를 기다릴지입니다.
         * @return 이름이 비었거나 이미 있거나(빼는 중인 것은 세지 않는다), 자리 · 회전이 유한하지 않거나, @p scene 이 이 서비스의 매니저가 아니면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool addSubLevel( Scene& scene, string_view name, string_view scenePath, const Placement& placement, SubLevelBuildStart start = SubLevelBuildStart::WhenRead );
        /** @brief `SubLevelBuildStart::OnRelease` 로 더한 하위 레벨의 짓기를 허락합니다. 없거나 이미 허락했으면 할 일이 없습니다. */
        void releaseBuild( string_view name );
        /** @brief 이름 @p name 의 하위 레벨이 짓기 허락을 기다리면 true 입니다(아직 읽는 중이어도). */
        bool isBuildHeld( string_view name ) const;
        /** @brief 이름 @p name 의 하위 레벨을 놓은 자리입니다. 없으면 nullopt 입니다. */
        optional<Placement> findPlacement( string_view name ) const;
        /** @brief 이름 @p name 의 하위 레벨을 뺍니다(다음 갱신에 내린다). 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool removeSubLevel( string_view name );
        /**
         * @brief `removeSubLevel` 과 같되 상태를 떠 둡니다 — 같은 이름 · 씬 · 자리를 다시 더하면 그 상태로 짓고, 내려가 있던 시간에 @p timeScale 을 곱해 따라잡습니다.
         * @details 실패한 하위 레벨은 떠 둘 것이 없어 그냥 뺀다. 다 짓기 전에 내리면 읽어 둔 것을 버리고, 떠 둔 상태로 짓던 것이면 그 상태를 그대로 다시 듭니다.
         * @param bSaveHeld false 면 내려가 있는 동안의 상태를 세이브에 싣지 않는다(같은 실행의 스냅숏에는 싣는다).
         */
        [[nodiscard]] bool stashSubLevel( string_view name, float32 timeScale, bool bSaveHeld = true );
        /** @brief 이름 @p name 으로 떠 둔 상태를 버립니다 — 다음 더하기는 문서로 짓습니다. 서 있는 하위 레벨은 그대로이고, 떠 둔 것이 없으면 할 일이 없습니다. */
        void discardHeldState( string_view name );
        /** @brief 씬을 내립니다(`Scene::shutdown`) — 하위 레벨을 모두 버립니다. 오브젝트는 씬이 지운다. */
        void endScene();

        /** @brief 빼기 · 짓기를 처리합니다(파일 머리말의 갱신). */
        void update( GameSeconds deltaTime ) override;
        /** @brief 매니저가 오브젝트를 비웠습니다(세이브 복원) — 하위 레벨을 모두 버립니다. 복원은 이어서 세이브에 실린 하위 레벨을 다시 세운다(`applySaveState`). */
        void onSceneCleared() override;
        /** @brief 짓던 하위 레벨을 버리고 짓기 대기로 되돌리고, 미리 읽어 붙든 에셋을 놓습니다 — 숨긴 오브젝트 · 배치 · 에셋이 내려가는 모듈 형식을 들 수 있다. 다음 갱신이 다시 짓는다. */
        void onModuleUnloading( string_view moduleName ) override;

        /**
         * @brief 하위 레벨의 오브젝트가 오르거나 내려갈 때마다 오르는 번호입니다(다 지음 · 내림 · 비움 · 복원). 셀 격자의 셀은 `SceneStreamingSubsystem::getChangeSerial` 이 센다.
         * @details 씬에 놓인 것을 따라 다시 재는 쪽(내비메시 입력 — `SceneDataLayerSubsystem::getGroupSerial` 자리)이 본다.
         */
        uint64 getContentSerial() const { return _contentSerial; }
        /** @brief 하위 레벨 수입니다(빼는 중 포함). */
        uint32 getSubLevelCount() const { return static_cast<uint32>( _listSubLevel.size() ); }
        /** @brief 다 지어 드러난 하위 레벨 수입니다. */
        uint32 getLoadedSubLevelCount() const;
        /** @brief 이름 @p name 의 하위 레벨 단계입니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGetSubLevelState( string_view name, SubLevelState& outState ) const;
        /** @brief 하위 레벨 이름을 더한 순서로 채웁니다(비우고 채운다). */
        void collectSubLevelNames( vector<string>& outListName ) const;
        /** @brief 오브젝트(또는 그 조상)가 이름 @p name 의 하위 레벨의 앵커 · 멤버면 true 입니다. 그 하위 레벨이 없거나 아직 서지 않았으면 false 입니다. */
        bool isObjectInSubLevel( string_view name, uint64 objectID ) const;
        /** @brief 오브젝트(또는 그 조상)가 든 하위 레벨의 이름입니다. 하위 레벨에 들지 않았으면(바탕 씬) 빈 글입니다. 돌려준 글은 다음 갱신까지 유효합니다. */
        string_view findSubLevelName( uint64 objectID ) const;
        /** @brief 소속 표에서 뺀 멤버 @p objectID 를 앵커 @p anchorObjectID 의 하위 레벨 목록에서도 뺍니다 — 하위 레벨을 내려도 남습니다(`Scene::releaseFromParts`). */
        void releaseObject( uint64 anchorObjectID, uint64 objectID );

        /** @brief 노드 목록을 그 자리에서 멤버로 옮깁니다(`makeMemberNodes` · 셀 내용이 같은 규칙). */
        static void rebaseMembers( vector<SceneDocument::GameObjectNode>& inoutListNode, string_view name, uint64 anchorFileID );

        /** @brief 씬에서 떼어 낸 하위 레벨의 내용입니다(세이브 `SavedSubLevel` · 내려가 상태만 남은 것 `HeldSubLevel` 의 공통 칸). */
        struct SubLevelContent
        {
            string                                _name{};
            string                                _scenePath{};
            Placement                             _placement{};
            vector<SceneDocument::GameObjectNode> _listNode{};
            float32                               _timeScale{ 1.0f }; ///< 내려가 있는 동안의 배속
            bool                                  _bHasCells{ false };
            bool                                  _bSaveHeld{ true }; ///< 내려가 있는 동안의 상태를 세이브에 싣는다(`stashSubLevel`)
            SceneStreamingSubsystem::SaveState    _cells{};           ///< 셀 격자의 달라진 상태
        };
        /**
         * @brief 세이브에 싣는 하위 레벨 하나입니다.
         * @details `_scenePath` 는 바이트에는 GUID 참조로 놓인다. 읽을 때 콘텐츠에 없는 씬이면 비운다(`readSaveState` 가 그 하위 레벨만 뺀다).
         *          `_listNode` 는 다 지었으면 떠 둔 상태(앵커 포함, `Snapshot`), 아니면 멤버 내용이다(앵커는 세울 때 만든다).
         */
        struct SW_API SavedSubLevel : SubLevelContent
        {
            bool     _bRead{ false }; ///< 지을 씬 오브젝트가 있다 — 읽는 중에 저장했으면 false 이고 복원이 문서를 다시 읽는다
            bool     _bHeld{ false }; ///< 내려가 상태만 들고 있다 — 복원이 짓지 않고 떠 둔 목록에 넣는다
            Duration _awayTime{};     ///< 찍을 때 상태를 뜬 채 내려가 있던 세계 시간

            void serializeState( StateIO& io );
        };
        /** @brief 세이브의 하위 레벨 몫입니다. 바이트 하나를 다 차지한다(읽기 끝에 남은 바이트가 없어야 한다). */
        struct SW_API SaveState
        {
            vector<SavedSubLevel> _listSubLevel;

            SW_DECLARE_STATE_IO();
        };
        /** @brief 하위 레벨마다 이름 · 씬 · 자리 · 지금 상태를 @p outState 에 채웁니다(비우고 채운다). 실패 · 빼는 중인 하위 레벨은 싣지 않습니다. 바이트로는 세이브 봉투의 씬 몫이 쓴다(`StateIO`). 지은 하위 레벨의 컴포넌트 상태를 못 떴으면 false 이고 @p outState 는 비어 있습니다. @p purpose 가 `SaveGame` 이면 세이브에 싣지 않기로 떠 둔 것(`stashSubLevel`)을 뺍니다. */
        [[nodiscard]] bool captureSaveState( SaveState& outState, SerializePurpose purpose = SerializePurpose::Snapshot ) const;
        /** @brief `SaveState` 를 쓴 바이트를 풉니다(검증 — 씬을 건드리지 않는다). 잘렸거나 자리 · 회전이 유한하지 않으면 오류를 남기고 false 입니다. 씬을 못 푸는 하위 레벨은 오류를 남기고 그것만 뺍니다. */
        [[nodiscard]] static bool readSaveState( const uint8* pData, size_t size, SaveState& outState );
        /** @brief 세이브의 하위 레벨을 @p scene 에 다시 세웁니다(매니저를 비운 뒤). 다음 갱신이 실린 상태로 짓습니다. 이름이 겹치면 오류를 남기고 뒤의 것을 건너뜁니다. */
        void applySaveState( Scene& scene, SaveState state );
        /**
         * @brief `applySaveState` 가 다시 세운 하위 레벨을 예산 없이 지금 짓습니다. 문서를 다시 읽는 것(읽는 중에 저장했다)은 그 읽기를 기다린 뒤 짓습니다.
         * @details 세이브 · 리플레이 키 복원이 씬 섹션 오브젝트를 세운 뒤 부른다. 다음 갱신에 맡기면 하위 레벨이 프레임 끝(`DestroyPost`)에 서서,
         *          그 앞의 물리 스텝이 하위 레벨 바디 없이 돌고 리플레이 키의 물리 상태도 그 바디를 짝짓지 못한다(`SceneStreamingSubsystem::Grid::instantiateRestoredCells` 와 같은 자리).
         */
        void instantiateRestoredSubLevels();

        /** @brief 다 지은 하위 레벨을 값으로 찍습니다. */
        [[nodiscard]] State captureState() const;
        /** @brief @p state 로 되돌립니다. 오브젝트는 짓지 않습니다 — 부르는 쪽이 같은 id 로 이미 복원했습니다. */
        void restoreState( Scene& scene, State state );

    private:
        /** @brief 워커와 나누는 읽기 결과입니다. 워커가 노드를 채운 뒤 단계를 올리고, 게임 스레드는 단계를 본 뒤에만 가져간다. */
        struct DocumentContent
        {
            vector<SceneDocument::GameObjectNode> _listNode; ///< 상시 멤버
            vector<SceneDocument::StreamingCell>  _listCell;
            SceneSettings                         _settings;
            string                                _contentPath;
            vector<string>                        _listPreloadAsset; ///< 쿠킹이 구운 프리로드 목록. 쿠킹 전 씬이면 워커가 노드의 글에서 모은 것
        };
        using DocumentRead = AsyncLoadResult<DocumentContent>;

        /** @brief 하위 레벨 하나입니다. `Scene::CellBuild` 가 `_listNode` 를 가리키므로 따로 든다(`unique_ptr`). */
        struct SubLevel
        {
            string                                _name;
            string                                _scenePath;
            Placement                             _placement{};
            uint64                                _anchorFileID{ 0 };
            uint64                                _anchorObjectID{ 0 };
            vector<SceneDocument::GameObjectNode> _listNode;          ///< 지을 씬 오브젝트(짓는 동안 바꾸지 않는다)
            shared_ptr<DocumentRead>              _pRead;             ///< 읽는 중인 결과(`Loading` 일 때만)
            shared_ptr<Scene::CellBuild>          _pBuild;            ///< 짓는 중인 진행(`Building` 일 때만)
            vector<uint64>                        _listObjectID;      ///< 앵커와 지은 멤버(씬 오브젝트마다 하나, 부품 제외). 내릴 때 자식까지 지운다
            optional<Duration>                    _heldSince;         ///< 떠 둔 상태로 짓는 중이면 그 상태를 뜬 세계 시간 — 다 지으면 따라잡고 비운다
            float32                               _timeScale{ 1.0f }; ///< 내려가 있는 동안의 배속
            SubLevelState                         _state{ SubLevelState::Queued };
            SubLevelBuildStart                    _start{ SubLevelBuildStart::WhenRead }; ///< `OnRelease` 인 동안 짓지 않는다
            bool                                  _bHold{ false };                        ///< 빼는 중이며 상태를 떠 둔다(`stashSubLevel`)
            bool                                  _bSaveHeld{ true };                     ///< 떠 둔 상태를 세이브에 싣는다(`SubLevelContent::_bSaveHeld`)
            bool                                  _bKeepNodes{ false };                   ///< `_listNode` 가 떠 둔 상태다 — 읽은 문서에서는 셀만 쓴다
            vector<SceneDocument::StreamingCell>  _listCell;                              ///< 셀을 나눈 씬의 셀(색인)
            SceneSettings                         _cellSettings;
            string                                _contentPath;
            SceneStreamingSubsystem::SaveState    _cellState;        ///< 격자를 더하면 얹을 상태
            vector<string>                        _listPreloadAsset; ///< 짓기 앞에 읽을 에셋(`DocumentContent::_listPreloadAsset`)
            SceneContentPreload                   _preload;          ///< 짓기 앞의 미리 읽기. 하위 레벨이 있는 동안 붙든다
        };

        /** @brief 내려가 상태만 남은 하위 레벨입니다. */
        struct HeldSubLevel : SubLevelContent
        {
            Duration _heldSince{};
        };

        /** @brief 빼는 하위 레벨의 상태를 `_listHeldSubLevel` 에 남깁니다(내리기 전에 부른다). */
        void stashState( SubLevel& subLevel );
        /**
         * @brief 같은 이름의 떠 둔 상태를 목록에서 꺼냅니다. 씬 · 자리가 같으면 @p subLevel 이 그 상태로 짓고(`Queued`, 읽던 문서는 버린다) true 입니다.
         * @details 내리기 요청 뒤 갱신 전에 다시 더하면 상태가 그 갱신에야 떠지므로, 짓기도 이것을 부릅니다.
         */
        bool takeHeldState( SubLevel& subLevel );
        /** @brief 이름의 하위 레벨입니다. 없으면 nullptr 입니다. */
        SubLevel*       findSubLevel( string_view name );
        const SubLevel* findSubLevel( string_view name ) const;
        /** @brief 이름 · 씬 · 자리 · 지을 씬 오브젝트로 하위 레벨을 목록 끝에 더합니다(`Queued`). */
        SubLevel& addSubLevel( string_view name, string_view scenePath, const Placement& placement, vector<SceneDocument::GameObjectNode> listNode );
        /** @brief 씬 문서 읽기를 워커에 겁니다(`Loading`). 워커가 없으면(도구 · 테스트) 이 자리에서 읽습니다 — 거두는 것은 그래도 갱신이다. */
        void requestDocument( SubLevel& subLevel );
        /** @brief 읽기가 끝났으면 거둡니다(`Loading` → `Queued` · `Failed`). 끝나지 않았으면 그대로입니다. */
        void collectDocument( SubLevel& subLevel );
        /** @brief 읽기 잡의 본문입니다(워커) — 문서를 읽고 하위 레벨로 받을 수 있는지 본 뒤 멤버 노드를 만듭니다. */
        static void readDocumentJob( const TaskArgs& args );
        /**
         * @brief 더한 순서대로 읽기를 거두고 짓습니다(갱신의 짓기 단계). @p budget 이 닳으면 멈추고 다음 부름이 잇습니다.
         * @param bWaitRead 걸린 문서 읽기를 기다린 뒤 거두고, 미리 읽기 없이 바로 짓습니다(결정적 실행 · 복원).
         */
        void instantiateSubLevels( FrameTimeBudget& budget, bool bWaitRead );
        /** @brief 앵커를 세우고 짓기를 시작합니다(`Queued` → `Building`). 앵커를 세우지 못하면 오류를 남기고 `Failed` 입니다. */
        void beginBuild( SubLevel& subLevel );
        /** @brief 이 서비스가 세운 앵커를 id 목록 앞에 넣습니다(이미 있거나 앵커가 없으면 그대로). 짓기가 끝난 뒤 · 내리기 전에 부른다. */
        void includeAnchorObject( SubLevel& subLevel );
        /** @brief 다 선 하위 레벨의 셀을 격자에 넘기고 떠 둔 셀 상태를 얹습니다. */
        void addCellGrid( SubLevel& subLevel );
        /** @brief 지금 셀 상태입니다 — 격자가 서 있으면 떠 오고, 아니면 얹기를 기다리는 것입니다. */
        [[nodiscard]] bool captureCells( const SubLevel& subLevel, SceneStreamingSubsystem::SaveState& outState ) const;
        /** @brief 하위 레벨의 오브젝트를 내리고 표에서 뺍니다. */
        void unloadSubLevel( SubLevel& subLevel );
        /** @brief 하위 레벨의 앵커와 드러난 멤버를 소속 표(`Scene::PartMembership`)에 넣습니다. */
        void addMembership( const SubLevel& subLevel );
        /** @brief 하위 레벨 목록 · 떠 둔 상태를 비우고 소속 표에서 뺍니다. 오브젝트는 건드리지 않습니다 — 부르는 쪽이 이미 지웠거나 갈아 끼웁니다. */
        void clearSubLevels();
        /** @brief 오브젝트(또는 그 조상)가 든 하위 레벨의 앵커 오브젝트 id 입니다. 하위 레벨에 들지 않았으면 nullopt 입니다. */
        optional<uint64> findAnchorObjectID( uint64 objectID ) const;
        /** @brief 이름 @p name 의 하위 레벨 앵커의 파일 id 입니다 — 넓은 값이라 씬 파일의 작은 id 와 겹치지 않고, 프로세스가 달라도 같다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static uint64 computeAnchorFileID( string_view name );
        /**
         * @brief 씬 문서 @p doc 의 씬 오브젝트를 앵커 @p anchorFileID 아래의 멤버로 옮깁니다(파일 id · 글 상태 범위 · 쿠킹 상태 범위 · 앵커 · 이름). 문서를 다시 쓰지 않고 @p outListNode 를 채운다.
         * @details 파일 안 씬 인스턴스를 펼치는 규칙(`SceneDocument::expandSceneInstances`)과 같다 — 앵커 없는 멤버는 이 앵커에, 안쪽 인스턴스의 멤버는 안쪽 앵커에 붙는다.
         */
        FUNCTION( TestCallable )
        static void makeMemberNodes( const SceneDocument& doc, string_view name, uint64 anchorFileID, vector<SceneDocument::GameObjectNode>& outListNode );

    private:
        Scene*                       _pScene;        ///< 하위 레벨을 받은 씬(빌림). 첫 더하기 · 복원이 정하고 `endScene` 이 놓는다
        GameObjectManager*           _pManager;      ///< 이 서비스의 매니저(빌림)
        TaskGroupHandle              _readTaskGroup; ///< 이 서비스가 낸 문서 읽기 전부(결정적 실행 · 소멸이 기다린다)
        vector<unique_ptr<SubLevel>> _listSubLevel;
        vector<HeldSubLevel>         _listHeldSubLevel; ///< 내려가 상태만 남은 것(이름마다 하나)
        uint64                       _contentSerial;    ///< `getContentSerial`
    };
} // namespace sw

/**
 * @file NetSimulationEditorSubsystem.h
 * @brief 에디터의 한 프로세스 재생입니다 — 서버 월드 1 + 클라이언트 월드 N 을 `NetSimulationHarness` 로 한 프로세스에서 돌리고, 월드마다 미리보기 뷰포트로 그립니다.
 * @details 멀티 프로세스 재생(`EditorNetPlaySessionSubsystem`)과 달리 한 디버거에서 서버 · 클라이언트 모두에 중단점을 걸 수 있고 결정적이다(언리얼 기본 PIE).
 *          - 월드의 씬은 `NetSimulationEditorSubsystem::PreviewSceneSource` 가 빌려 준 미리보기 씬이다. 렌더는 씬마다 따로라 활성 씬과 섞이지 않는다.
 *          - 게임은 `NetSimulationGameRegistry` 에 올라온 것만 고른다(키트 세션을 구현한 게임만 — 게임 모듈은 활성 씬 하나를 가정한다).
 *          - 입력은 포커스된 월드 하나만 받는다(`NetSimulationHarness::setInputFocus`). 창이 클릭된 월드를 넘긴다.
 *          - 월드는 게임 단계(`EditorGameStepRegistration`)에서 돈다. 탭은 그린 프레임의 시간만 요청한다 — 그리는 중에 월드를 돌리면 UI 갱신이 시뮬레이션만큼 길어진다.
 *          - 진행은 고정 스텝이다. 프레임 시간을 모아 스텝 간격마다 `step` 하고, 한 프레임에 `kMaxStepsPerFrame` 을 넘기지 않는다(중단점 뒤 몰아 돌지 않게).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/FixedStepTimer.h"

#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Engine/Base/SceneKey.h"

namespace sw
{
    class SceneSubsystem;
} // namespace sw

namespace sw::editor
{
    class EditorPreviewViewport;

    /**
     * @class NetSimulationEditorSubsystem
     * @brief 하니스 · 씬 공급자 · 월드마다 뷰포트를 함께 가집니다. 확장의 에디터 서브시스템이다(`SW_EDITOR_SUBSYSTEM`) — Multiplayer 창의 In process 탭이 돌리고
     *        자동화 감시 값(`Editor.NetSimulation*`)이 읽는다. 둘 다 `editor::EditorSubsystem::findSubsystem<NetSimulationEditorSubsystem>()` 으로 찾는다(정적 "지금 세션" 칸이 없다).
     * @details 세션은 에디터에 하나다 — 언리얼 PIE 세션을 에디터 엔진이 갖는 것과 같은 자리. 확장이 내려가면 범위에서 떼고 종료가 하니스를 내린다.
     */
    class NetSimulationEditorSubsystem final : public EditorSubsystem
    {
    public:
        /** @brief 한 프로세스 재생의 시작 설정입니다. */
        struct Desc
        {
            string                      _gameName;         ///< `NetSimulationGameRegistry` 의 이름(필수)
            int32                       _clientCount{ 2 }; ///< 처음 붙일 클라이언트 수(1 ~ `kMaxClients`)
            NetSimulationLinkConditions _conditions{};     ///< 모든 클라이언트 회선의 조건
            NetSimulationDesc           _harness{};        ///< 하니스 설정. `_pSceneSource` 는 세션이 채운다
        };

        SW_SUBSYSTEM_NAME( "NetSimulationEditorSubsystem", MemoryTag::Editor );
        static constexpr int32 kMaxClients       = 4;
        static constexpr int32 kMaxStepsPerFrame = 4;

        NetSimulationEditorSubsystem();
        ~NetSimulationEditorSubsystem() override;

        NetSimulationEditorSubsystem( const NetSimulationEditorSubsystem& )            = delete;
        NetSimulationEditorSubsystem& operator=( const NetSimulationEditorSubsystem& ) = delete;

        void resetToFreshEditor() override { stop(); }
        /** @brief 확장이 내려가거나 에디터가 닫힐 때 하니스를 내립니다. */
        void shutdownSubsystem() override { stop(); }

        /** @brief 하니스를 세우고 클라이언트를 붙입니다. 실패하면 그 이유이고 아무것도 남기지 않습니다. */
        [[nodiscard]] expected<void> start( const Desc& settings );
        /** @brief 뷰포트를 놓고 하니스를 내립니다(씬은 하니스가 공급자에 돌려준다). 돌고 있지 않으면 아무것도 하지 않습니다. */
        void stop();
        bool isRunning() const { return _pHarness != nullptr; }
        /** @brief 돌고 있는 세션에 클라이언트 하나를 늦게 붙입니다(시작 설정의 회선 조건). 그 월드 번호이고, 돌지 않거나 `kMaxClients` 에 닿았거나 월드가 서지 못하면 그 이유입니다. */
        [[nodiscard]] expected<int32> addClient();

        /** @brief 프레임 시간 @p frameTime 만큼의 진행을 요청합니다. 그 프레임의 게임 단계(`updateRequested`)가 합니다. 돌고 있지 않으면 버립니다. */
        void requestUpdate( GameSeconds frameTime );
        /** @brief 요청받은 시간을 모아 고정 스텝을 진행하고 요청을 비웁니다. 요청이 없으면 진행하지 않습니다(탭이 보이지 않는 프레임). 진행한 스텝 수를 돌려줍니다. */
        uint32 updateRequested();
        /** @brief 입력을 받을 월드를 정합니다(0 = 서버, N = 클라이언트, −1 = 없음). */
        bool  setInputFocus( int32 worldIndex );
        int32 getInputFocus() const;

        /** @brief 그릴 월드 번호입니다(서버 0 다음 클라이언트 들어온 순서). */
        void collectWorldIndices( vector<int32>& outListWorldIndex ) const;
        /**
         * @brief @p worldIndex 월드의 뷰포트입니다. 처음 부를 때 그 월드의 씬을 붙입니다. 월드가 없거나 이 프레임에 다른 월드를 이미 붙였으면 nullptr 입니다(다음 프레임에 붙는다).
         * @details 붙이기(렌더 타깃)와 조명 환경 스폰은 월드마다 몇 ms 라, 탭이 그린 프레임(`requestUpdate`)마다 뷰포트 하나나 조명 환경의 부분 하나만 한다.
         *          붙은 뷰포트를 다시 물으면 남은 부분을 하나 놓는다.
         */
        EditorPreviewViewport* findViewport( int32 worldIndex );
        /** @brief 하니스입니다. 돌고 있지 않으면 nullptr 입니다. */
        NetSimulationHarness* getHarness() const { return _pHarness.get(); }
        /** @brief 다 붙인 뷰포트 수입니다(탭이 보여 `findViewport` 로 월드의 씬을 붙이고 조명 환경까지 놓은 월드 수). */
        int32 getViewportCount() const;

    private:
        /**
         * @class PreviewSceneSource
         * @brief 월드마다 미리보기 씬 하나를 만들어 빌려 주고, 돌려받으면 내립니다. 씬 키로 렌더 뷰를 찾게 합니다.
         * @details 미리보기 씬은 활성 씬과 따로 렌더된다(씬마다 렌더러). 정책은 틱 없음(하니스가 매니저를 직접 틱한다) · 물리 켬 ·
         *          오디오 끔(오디오 엔진이 하나라 월드끼리 덮어쓴다) · 플레이 없음(하니스가 `beginPlay` 를 부른다)이다.
         */
        class PreviewSceneSource final : public INetSimulationSceneSource
        {
        public:
            /** @brief @p sceneManager 는 이 객체보다 오래 살아야 합니다. */
            explicit PreviewSceneSource( SceneSubsystem& sceneManager );
            ~PreviewSceneSource() override;

            Scene* acquireScene( NetPeerRole role, int32 worldIndex ) override;
            void   releaseScene( Scene& scene ) override;

            /** @brief @p worldIndex 월드에 빌려 준 씬의 키입니다(`SceneSubsystem::getPreviewSceneKey`). 빌려 준 씬이 없으면 비어 있습니다. */
            optional<SceneKey> findSceneKey( int32 worldIndex ) const;

        private:
            struct BorrowedScene
            {
                Scene*   _pScene{ nullptr };
                int32    _worldIndex{ constant::InvalidIndex::kInt32 };
                SceneKey _sceneKey{};
            };

            SceneSubsystem*       _pSceneManager;
            vector<BorrowedScene> _listBorrowed;
        };

        struct WorldView
        {
            int32                             _worldIndex{ constant::InvalidIndex::kInt32 };
            uint32                            _environmentPartCount{ 0 }; ///< 차례가 지난 조명 환경 부분 수(놓지 않는 부분도 센다)
            unique_ptr<EditorPreviewViewport> _pViewport{};
        };

        /** @brief @p view 의 조명 환경에서 다음 부분(방향광 · 바닥 · 하늘) 하나를 월드 씬에 놓습니다. 이 프레임의 몫을 이미 썼거나 남은 부분이 없으면 아무것도 하지 않습니다. */
        void spawnNextEnvironmentPart( WorldView& view );

    private:
        unique_ptr<PreviewSceneSource>        _pSceneSource;
        unique_ptr<INetSimulationGame>        _pGame;
        optional<NetSimulationPreviewFraming> _framing; ///< 시작한 게임 항목의 카메라 · 바닥(`NetSimulationGameEntry::_framing`). 월드 뷰포트를 만들 때 쓴다
        unique_ptr<NetSimulationHarness>      _pHarness;
        vector<WorldView>                     _listView;
        FixedStepTimer                        _stepTimer;     ///< 프레임 시간 → 하니스 틱 간격의 고정 스텝
        GameSeconds                           _requestedTime; ///< 탭이 그린 프레임이 요청한 진행 시간. 게임 단계가 꺼낸다
        NetSimulationLinkConditions           _conditions;    ///< 시작 설정의 회선 조건 — 늦게 붙는 클라이언트도 같은 회선이다
        uint8                                 _bViewAttached; ///< 이 프레임에 뷰포트 하나를 붙였거나 조명 환경의 부분 하나를 놓았다. `requestUpdate` 가 푼다
    };
} // namespace sw::editor

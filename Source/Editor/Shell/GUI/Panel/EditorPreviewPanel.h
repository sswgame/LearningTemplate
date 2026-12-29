/**
 * @file EditorPreviewPanel.h
 * @brief 미리보기 씬(숨은 월드)을 가진 툴 창의 기반 클래스입니다. 머티리얼, 프리팹, 캐릭터 편집 창이 이것을 상속합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPreviewViewport.h"
#include "Editor/Shell/Widget/Model/EditorTimelineState.h"

#include "Foundation/Base/GameObjectHandle.h"

namespace sw
{
    struct ScenePlaySnapshot;
    struct ScenePreviewPolicy;

    class CommandStack;
    class GameObject;
} // namespace sw

namespace sw::editor
{
    class EditorSelectionSubsystem;

    /**
     * @class EditorPreviewPanel
     * @brief 문서 패널(`EditorDocumentPanel`)에 미리보기 씬 뷰포트와 창 범위의 선택, Undo 를 더한 기반 클래스입니다.
     * @details 언리얼의 `FAssetEditorToolkit` 과 `FPreviewScene`, 유니티의 `EditorWindow` 와 `PreviewRenderUtility` 에 해당합니다.
     *
     *          파생 창이 지킬 계약
     *          - 내용을 그릴 때 먼저 `beginPreviewFrame()` 을 부른다. 처음 부를 때 씬을 만들고(`getPreviewPolicy`, `getPreviewEnvironment`)
     *            `populatePreviewScene` 을 한 번 부른다. 포커스가 바뀌면 초점 씬을 등록하거나 해제한다(Undo 스택은 문서 패널 기반의 것을 패널 관리자가 건다).
     *          - 뷰포트 위치에서 `drawPreviewViewport( size )` 를 부른다. 이 함수를 부른 프레임만 그리므로, 가려진 탭은 그리지 않는다.
     *          - 미리보기 씬의 오브젝트 편집은 거래(`EditorTransaction::recordModify` — 오브젝트의 씬으로 스택을 고른다)와 `getDocumentCommandStack` 으로 창의 스택(문서의 스택)에 남긴다. 창이 포커스일 때
     *            Ctrl+Z 는 이 스택만 되돌리고(`editor::EditorFocusUtil::getFocusedCommandStack`), 메인 씬 기록은 그대로 둔다. 창을 닫으면 스택도 사라진다
     *            (되돌리기 어려운 결정 4). 문서 텍스트 편집(`DocumentEditRecorder`)도 이 스택에 남는다(`getDocumentCommandStack`, 감사 P0-2) —
     *            창에 포커스를 둔 Ctrl+Z 가 그 편집을 되돌리고, 창을 닫으면(`releasePreview`) 씬 편집과 함께 버린다.
     *          - 선택은 창마다 따로 있다(`getPreviewSelection`, 이 창의 씬과 스택에 묶인 `EditorSelectionSubsystem`). 창이 포커스를 얻거나 선택이 바뀌면
     *            인스펙터가 그 선택을 대상으로 삼는다(`editor::EditorFocusUtil::getFocusedSelection`). 인스펙터의 값과 구조 편집, 전역 명령(삭제, 정렬 등)의 기록은
     *            이 창의 스택에 남는다. `EditorTransaction` 이 오브젝트가 있는 씬으로 스택을 고르기 때문이다.
     *          - 미저장은 창 스택의 판 번호가 저장 지점과 다른 것이다(`EditorDocumentPanelBase::isDocumentDirty`). 그래서 파생 창이 미리보기 씬 편집을
     *            따로 알릴 필요가 없다. 저장 경로 밖에서 문서를 쓰면 `clearDocumentDirty`, 문서를 다시 만들면 `resetDocumentHistory` 를 부른다.
     *            닫기 확인은 `EditorPanel::requestClose` 가 한다.
     *          - 창을 닫거나(`onPanelClosed`) 종료할 때(`shutdown`) 기반 클래스가 씬, 렌더 타깃, 초점, 창 스택을 한 곳(`releasePreview`)에서 놓는다.
     *            다시 열면 첫 `beginPreviewFrame` 이 씬을 새로 만들고 `populatePreviewScene` 을 다시 부른다 — 파생 창은 거기서 앞 씬을 가리키던
     *            핸들 · "놓았다" 표시를 모두 비운다(objectID 는 씬의 매니저마다 따로 세므로 낡은 핸들이 새 씬의 다른 오브젝트로 풀릴 수 있다).
     *            열린 문서(편집 사본)는 패널에 남는다. 닫기는 미저장 확인(`requestClose`)을 거친 뒤라 버릴 편집이 없다.
     *            파생 창이 `shutdown` 을 재정의하면 기반 클래스의 것을 부른다.
     */
    class SW_EDITOR_API EditorPreviewPanel : public EditorDocumentPanel
    {
    protected:
        /** @brief 뷰포트와 편집 칸을 나눈 자리입니다(`drawPreviewViewportBesideEditor` 가 정하고 `beginPreviewEditor` 가 쓴다). */
        struct EditorSplit
        {
            float2 _viewSize{};              ///< 그린 뷰포트의 크기(이번 프레임에 잰 화면 px). 편집 칸은 높이가 같다
            uint8  _bSideBySide{ SW_FALSE }; ///< 편집 칸이 뷰포트 오른쪽이다. 아니면 아래다
        };

    public:
        ~EditorPreviewPanel() override;

        void shutdown() override;

        /** @brief 카메라와 렌더 타깃을 가진 미리보기 뷰포트입니다. */
        EditorPreviewViewport&       getPreviewViewport() { return _viewport; }
        const EditorPreviewViewport& getPreviewViewport() const { return _viewport; }
        /** @brief 미리보기 뷰포트가 렌더러에 그려 달라고 알린 프레임 수입니다. 미리보기 패널마다 있는 감시 값 `Editor.<패널>SceneFrames` 가 읽는다. */
        uint32 getPreviewSceneFrameCount() const { return _viewport.getSubmittedFrameCount(); }
        /** @brief 미리보기 씬과 창의 스택에 묶인 창 범위 선택입니다. 씬을 만들기 전에는 묶이지 않은 빈 선택입니다. */
        EditorSelectionSubsystem& getPreviewSelection() { return *_pSelection; }

        /**
         * @brief 감시 값 본문 — 지금 연 문서가 `gv_editorWatchAsset`(`guid:` 참조나 에셋 id)이면 @p outValue 를 1, 아니면 0 으로 하고 true 를 돌려줍니다.
         *        `guid:` 를 풀지 못하면 false 입니다(값 없음, `EditorWatchUtil::findWatchedAssetPath`).
         */
        [[nodiscard]] bool tryGetDocumentIsWatchAsset( float64& outValue ) const;

    protected:
        EditorPreviewPanel( const EditorAssetType& type, EditorDocumentLoadPolicy loadPolicy, EditorPanelSize initialSize = EditorPanelSize{} );

        /** @brief 씬의 틱 정책입니다. 기본은 틱만 돌리고 물리, 오디오, 플레이는 끕니다. */
        virtual ScenePreviewPolicy getPreviewPolicy() const;
        /** @brief 조명 환경 프리셋입니다. 기본은 방향광 + 바닥입니다. */
        virtual EditorPreviewEnvironment getPreviewEnvironment() const { return EditorPreviewEnvironment{}; }
        /** @brief 씬을 만든 직후 한 번 부릅니다. 파생 창이 미리보기 대상(구, 프리팹, 캐릭터)을 스폰합니다. */
        virtual void populatePreviewScene( Scene& /*scene*/ ) {}
        /**
         * @brief 맞춤(F)이 화면에 담을 구입니다. 파생 창이 미리보기 대상의 중심과 반지름을 돌려줍니다. 담을 것이 없으면 false 이고 맞춤 단추를 끕니다.
         * @details 창을 처음 열 때의 카메라(`populatePreviewScene` 의 `frameSphere`)와 같은 값을 돌려주면 된다 — 사용자가 돌리고 멀어진 뒤 되돌아오는 길이다.
         */
        virtual bool tryGetPreviewFrameSphere( float3& /*outCenter*/, float32& /*outRadius*/ ) const { return false; }
        /** @brief 막대의 모델 고르기가 보일 내장 도형 이름입니다(`MeshAssetFormat::kArrBuiltinName`). 대상을 도형에 입혀 보이는 창(머티리얼)만 돌려주고, 비면 고르기를 보이지 않습니다. */
        virtual string_view getPreviewModel() const { return {}; }
        /** @brief 막대에서 고른 내장 도형으로 미리보기 대상을 바꿉니다. `getPreviewModel` 이 이름을 돌려주는 창만 불린다. */
        virtual void setPreviewModel( string_view /*meshID*/ ) {}
        /** @brief 문지르기 막대가 보일 시각과 길이(초)입니다. 시간축이 있는 미리보기(클립 · 짝 애니메이션)만 true 를 돌려줍니다. */
        virtual bool tryGetPreviewTimeline( float32& /*outTime*/, float32& /*outDuration*/ ) const { return false; }
        /** @brief 문지르기 막대를 끌었을 때 그 시각(초)으로 옮깁니다. `tryGetPreviewTimeline` 이 true 인 창만 불린다. */
        virtual void seekPreviewTimeline( float32 /*seconds*/ ) {}

        /** @brief 그리기 앞부분에서 부릅니다(View — 창 포커스만 읽는다). 씬 만들기와 초점은 Model `preparePreviewFrame` 이 한다. */
        void beginPreviewFrame();
        /**
         * @brief 뷰포트를 @p size 로 그립니다. 창이 포커스이거나 마우스가 올라가 있으면 카메라 입력을 받습니다.
         * @param bOrbitBlocked 기즈모가 마우스를 가졌으면 true 입니다(`EditorPreviewGizmo::hasMouse`). 기즈모를 쓰지 않는 창은 false 입니다.
         */
        void drawPreviewViewport( const float2& size, bool bOrbitBlocked );
        /**
         * @brief 패널의 남은 공간을 채우는 뷰포트 크기입니다(높이는 공용 최소 높이 200 px × DPI 배율 이상). 폭은 세로 스크롤바가 있든 없든 같다 — 늘 스크롤바 자리를 뺀다.
         * @details 최소 높이로 넘치면 스크롤바가 생겨 폭이 줄고, 줄어든 폭에서는 넘치지 않아 스크롤바가 사라지는 되먹임이 있었다(프레임마다 폭이 스크롤바 폭만큼
         *          오가며 렌더 타깃을 다시 만들었다). 미리보기 패널마다 같은 세 줄을 따로 적던 것을 이 한 곳으로 모았다.
         */
        float2 computeViewportFillSize() const;
        /**
         * @brief 남은 공간을 뷰포트와 고른 항목의 편집 칸으로 나누고 뷰포트를 그립니다. 창 폭이 편집 칸의 두 배보다 좁으면 편집 칸은 뷰포트 아래로 내려갑니다.
         * @details 뷰포트 위에 겹쳐 그릴 것과 자동화 표식은 이 호출과 `beginPreviewEditor` 사이에 둡니다. @p bOrbitBlocked 는 `drawPreviewViewport` 와 같습니다.
         */
        [[nodiscard]] EditorSplit drawPreviewViewportBesideEditor( bool bOrbitBlocked );
        /** @brief 나눈 자리 @p split 에 편집 칸(자식 창 @p pID)을 엽니다. 범위 끝에서 닫힙니다. */
        [[nodiscard]] static ScopedEditorChild beginPreviewEditor( const EditorSplit& split, const utf8* pID );
        /** @brief 모듈 리로드로 맡아 둔 미리보기 상태가 남아 있으면 저장 앞에 되돌립니다 — 컴포넌트가 빠진 씬을 저장하지 않는다. */
        [[nodiscard]] bool prepareDocumentForSave() override;

        /**
         * @brief 닫히면 미리보기 씬 · 렌더 타깃 · 창 스택을 놓습니다(`releasePreview`). 닫힌 창은 그려지지 않아 `beginPreviewFrame` 의 `applyWindowFocus( false )` 가 다시 돌지 않습니다.
         * @details 언리얼은 에셋 편집기를 닫으면 `FPreviewScene` 을 파괴한다 — 닫힌 창의 씬 · 타깃이 세션 끝까지 남지 않게 같은 수명을 따른다(감사 E-14).
         */
        void onPanelClosed() override { releasePreview(); }
        /** @brief 미리보기 씬입니다. 아직 그린 적이 없으면 nullptr 입니다. */
        Scene* getPreviewScene() const { return _viewport.getScene(); }

    private:
        /**
         * @brief 뷰포트 위 재생 막대입니다 — 재생/멈춤 · 한 프레임 · 속도 · 문지르기 · 맞춤 · 바닥 · 축, 둘째 줄에 하늘 · 모델(언리얼 애셋 편집기 뷰포트 툴바 · Persona 재생 막대).
         * @details 재생과 속도는 미리보기 씬의 세계 시계(`SceneTimeClocks`) 배속으로 건다 — 애니메이션 · 파티클 · 물리가 한 번에 따른다.
         */
        void drawPreviewBar( const float2& origin, const float2& size );
        /** @brief 재생 막대의 둘째 줄입니다 — 하늘(기본 · `EditorToolDefaults::_listPreviewSky`)과 모델 고르기. 고를 것이 없는 창에는 줄이 없습니다. @p scope 는 자동화 표식의 머리다. */
        void drawPreviewStageRow( string_view scope );
        /**
         * @brief 재생 막대가 고친 값을 미리보기 씬에 겁니다(Model). 바뀐 바닥 보임(`_bFloorChanged`)을 바닥 오브젝트에, 고른 하늘 · 모델을 씬에, 멈춤 · 속도(@p speed, 고른 칸) · 한 프레임 요청을 시간 배율에.
         * @details 막대(View)는 값만 고치고 씬을 만지지 않는다. 막대를 그린 뒤 같은 프레임에 부르므로 예전처럼 그 프레임의 씬 틱부터 따른다.
         */
        void applyPreviewBar( float32 speed );
        /**
         * @brief 미리보기 씬이 아직 없으면 만들고(`ensurePreviewScene`) @p bFocused 로 초점 씬 · 창 선택을 등록하거나 해제합니다(Model). `beginPreviewFrame` 이 부른다.
         * @details 미리보기 씬은 창(UI)이 쥔 씬이다 — 언리얼 `FPreviewScene` 을 에셋 편집기가 들고 유니티 `PreviewRenderUtility` 를 창이 드는 것과 같다. 에디터 UI 는 게임 스레드에서 돌므로
         *          (스레드 분리는 하지 않는다) 만들기 · 지우기 · 편집을 게임 단계 명령으로 미루지 않고, View 가 씬을 만지지 않게 Model 함수 한 곳으로만 들어간다.
         */
        void preparePreviewFrame( bool bFocused );
        /** @brief 미리보기 씬이 아직 없으면 만들고, 창 선택을 그 씬에 묶고, 파생 창이 내용을 채우게 하고, 카메라를 맞춥니다. */
        void ensurePreviewScene();
        /** @brief 재생 막대 상태(시간 배율 · 바닥 · 축)를 감시 값이 읽는 자리에 남깁니다(가장 최근에 그린 창의 것). */
        void publishPreviewBarState( float32 speed ) const;
        /** @brief 맞춤: 파생 창이 준 구로 카메라를 되돌립니다. */
        void framePreviewSubject();
        /** @brief @p bFocused 면 초점 씬과 창 선택을 이 창의 것으로 등록하고, 아니면 이 창이 등록해 둔 초점 씬을 해제합니다. Ctrl+Z 의 스택은 패널 관리자가 건다(`findPanelCommandStack`). */
        void applyWindowFocus( bool bFocused );
        /** @brief 초점과 선택 바인딩을 풀고 창 스택을 비운 뒤 씬과 렌더 타깃을 놓습니다. 닫기와 종료가 같이 쓰며 여러 번 불러도 됩니다. */
        void releasePreview();
        /**
         * @brief 모듈을 내리기 전에(`ModulePhase::Unloading`) 그 모듈의 컴포넌트를 가진 미리보기 오브젝트의 상태를 맡아 둡니다.
         * @details 엔진이 그 컴포넌트를 지운다(코드가 사라진다). 메인 씬은 게임 상태 봉투가 되돌리지만 미리보기 씬은 창의 것이다 — 되돌리지 않으면 열린 프리팹의 다음 저장이 그 컴포넌트를 잃는다.
         */
        void onModuleUnloading( string_view moduleName );
        /** @brief 맡아 둔 상태를 같은 오브젝트(같은 id)에 되돌립니다. 새 이미지가 오른 뒤의 첫 그리기나 저장이 부른다. 맡은 것이 없으면 아무것도 하지 않습니다. */
        void restoreModuleState();
        /** @brief 지금 연 문서가 @p assetPath(에셋 id)이고 읽기에 성공했으면 true 입니다. 읽지 못했으면 편집 사본은 앞 문서의 값이다. */
        bool hasDocument( string_view assetPath ) const { return getLoadedAssetPath() == assetPath && isDocumentLoaded() && isDocumentLoadFailed() == false; }

    private:
        EditorPreviewViewport                _viewport;
        EditorTimelineState                  _scrubTimeline;  ///< 재생 막대의 문지르기 눈금자 상태(시퀀서와 같은 시간축 위젯 `EditorTimeline`)
        optional<string>                     _requestedSky;   ///< 막대가 고른 하늘 프리팹(비면 기본 하늘) — `applyPreviewBar` 가 씬에 걸고 지운다
        string_view                          _requestedModel; ///< 막대가 고른 내장 도형(정적 글). 비면 바꾼 것이 없다
        unique_ptr<EditorSelectionSubsystem> _pSelection;
        unique_ptr<ScenePlaySnapshot>        _pModuleState;                ///< 모듈 리로드 동안 맡은 오브젝트 상태(`onModuleUnloading`). 없으면 nullptr
        Subscription                         _moduleUnloadingSubscription; ///< 미리보기 씬이 있는 동안
        uint8                                _bFocusApplied  : 1;          ///< 이 창이 초점 씬을 등록해 두었다
        uint8                                _bPreviewPaused : 1;          ///< 재생 막대의 멈춤
        uint8                                _bFloorShown    : 1;          ///< 바닥을 보인다
        uint8                                _bAxesShown     : 1;          ///< 축 방향 표시를 그린다
        uint8                                _bFloorChanged  : 1;          ///< 막대가 바닥 보임을 바꿨다 — `applyPreviewBar` 가 씬에 걸고 지운다
        float2                               _previewBarSize;              ///< 앞 프레임 재생 막대 크기
        uint32                               _speedIndex;                  ///< 재생 속도 칸(`kArrPreviewSpeed` 의 번호)
        uint32                               _stepFramesLeft;              ///< 멈춘 채 한 프레임 나아가기 — 남은 프레임만큼 속도로 돈다
    };
} // namespace sw::editor

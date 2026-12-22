/**
 * @file CharacterEditorPanel.h
 * @brief 캐릭터 편집 창 패널 — 소켓 파일 편집(목록 · 추가 · 이름 바꾸기 · 변환 · 좌우 대칭 · 저장), 스켈레톤 본 트리와 레퍼런스 포즈 편집, 외형 선택 편집(슬롯 · 세트 입히기 ·
 *        체형 · 꾸미기 값 · 규칙 설명 · 프리셋 파일 저장 · 피팅 확인 표시)과, 그 선택을 입은 몸을 보이는 미리보기 씬.
 * @details 상태와 명령(팩 데이터 · 파일 읽기 · 저장 · 프리셋 · 내보내기 · 고른 것)은 모델(`CharacterEditorViewModel`, 편집 모델 셋을 든다)이 하고 이 패널은 그리기와 미리보기 동기화만 한다.
 *          - 문서: 소켓 파일(`*.sockets.xml`, 종류 `EditorAssetTypeIDs::kData`)이 이 창의 문서다(`EditorDocumentPanel` 계약). 콘텐츠 브라우저에서 소켓 파일을 고르면 이 창이 그 파일로 바뀌고,
 *            고른 것이 없으면 팩 데이터의 소켓 파일을 연다. 저장은 소켓과 레퍼런스 포즈 둘 다(미저장 확인 · 닫기 확인이 같은 계약).
 *          - 파일 가름: 그리기 · 입력 · 감시 값은 `CharacterEditorPanel.cpp`(MVVM View — 씬 헤더를 보지 않는다), 문서 · 미리보기 씬 동기화(몸 · 기즈모 대리 · 제약 리그) · 썸네일은
 *            `Model/CharacterEditorPanelScene.cpp`(ImGui 없음)이고, 미리보기 탭 값 모으기(소켓 축 · 관통 점 · 몸 집기 윤곽 · 애니메이션 줄)와 그 명령도 거기 있다.
 *          - 미리보기 몸: 미리보기 씬(`EditorPreviewPanel`)에 몸 오브젝트 하나(`SkeletalMeshComponent` + `CharacterAppearanceComponent`)를 세우고, 외형 선택이 바뀔 때마다
 *            `CharacterAppearanceComponent::previewSelection` 으로 이 창의 외형 데이터(모델의 `AppearanceDatabase`)를 입힌다. 게임 서비스(메인 씬의 것)는 보지 않는다.
 *            선택에 기준 프리셋이 없으면 팩 데이터의 `previewPreset` 위에 입힌다. 외형 데이터를 읽기 전에는 몸이 없다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Countdown.h"

#include "Editor/Common/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Viewport/EditorPreviewGizmo.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodyCustomizationViewModel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodySurfacePick.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterEditorViewModel.h"

#include "Foundation/Object/GameObjectHandle.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct Ray;
    struct ScenePreviewPolicy;
} // namespace sw

namespace sw::editor
{
    class SocketPreviewFrame;

    /**
     * @class CharacterEditorPanel
     * @brief 캐릭터 편집 확장의 도구 패널입니다.
     */
    class CharacterEditorPanel final : public EditorPreviewPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 열기(`EditorPanelRegistrySubsystem::setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "charactereditor.main";

        /** @brief 자동화 감시 값이 읽는 값입니다. 패널이 그릴 때마다 게시합니다(게임 스레드). 값은 이 패널 인스턴스의 것이라 에디터마다 따로이고 패널과 함께 사라집니다. */
        struct Published
        {
            uint32  _boneCount{ 0 };
            uint32  _socketCount{ 0 };
            uint32  _equippedSlotCount{ 0 };
            uint32  _presetCount{ 0 };
            uint32  _exportCount{ 0 };             ///< 이 패널이 데이터 프리셋으로 내보낸 수
            uint32  _previewAssembleCount{ 0 };    ///< 미리보기 몸을 조립한 수(미리보기 탭을 그릴 때 게시)
            uint32  _clipPlaying{ 0 };             ///< 미리보기 몸이 고른 클립을 재생 중이면 1(미리보기 탭을 그릴 때 게시)
            uint32  _penetrationMarkCount{ 0 };    ///< 지난 그리기에 뷰포트에 찍은 관통 점 수
            uint32  _previewPickVertexCount{ 0 };  ///< 집기 오브젝트(몸 + 부품) 메시의 정점 수 합(미리보기 탭을 그릴 때 게시 — 부품이 빠지거나 몸이 다시 구워지면 바뀐다)
            uint32  _bodyPickCount{ 0 };           ///< 뷰포트에서 몸 · 부품 표면을 맞힌 집기 수(층 배치 · 구간 고르기)
            uint32  _socketGizmoPlaced{ 0 };       ///< 고른 소켓에 기즈모 표식을 놓았으면 1
            float32 _selectedSocketX{ 0.0f };      ///< 고른 소켓의 로컬 위치 x(m) — 시나리오가 기즈모 끌기 · 되돌리기를 본다
            uint32  _statusSet{ 0 };               ///< 상태 줄에 글(오류 · 진행)이 있으면 1 — 시나리오가 편집 오류가 남지 않았는지 본다
            uint32  _bodyLayerCount{ 0 };          ///< 외형 선택의 피부 층 수(몸 탭을 그릴 때 게시)
            uint32  _bodyHiddenSlotCount{ 0 };     ///< 플레이어가 숨긴 슬롯 수(몸 탭을 그릴 때 게시)
            uint32  _bodyDataDirty{ 0 };           ///< 몸 데이터 파일(채널 매핑 · 프로필 · 구간)에 저장하지 않은 편집이 있으면 1
            uint32  _bodyDataSerializeMicros{ 0 }; ///< 몸 데이터 편집 한 번이 글을 다시 쓰는 데 든 시간(마이크로초, 세 파일 중 큰 것 — 몸 탭을 그릴 때 게시)
        };

        /**
         * @brief 미리보기 탭이 이번 프레임에 그릴 값입니다. 메인 스레드가 씬을 읽어 모으고(`gatherPreview`), View 는 이 값만 그린다.
         * @details 선은 월드 선분 값(`EditorVisualizerLine`)이라 뷰포트 시각화와 같은 그리기(`EditorViewportVisualizer::drawLines`)를 쓴다.
         */
        struct PreviewViewState
        {
            vector<EditorVisualizerLine> _listSocketAxisLine;  ///< 소켓 파일의 소켓 축(고른 소켓은 길고 밝다)
            vector<EditorVisualizerLine> _listPenetrationLine; ///< 피팅 관통 점의 십자(점마다 셋)
            vector<EditorVisualizerLine> _listPickLine;        ///< 몸 집기 — 강조 구간 윤곽과 집은 자리 십자
            uint32                       _assembleCount{ 0 };  ///< 미리보기 몸이 외형을 조립한 수
            bool                         _bHasBody{ false };
            bool                         _bHasAnimator{ false };
            bool                         _bClipPlaying{ false };
        };

        CharacterEditorPanel();
        ~CharacterEditorPanel() override; // `SocketPreviewFrame` 는 앞 선언이라 `unique_ptr` 가 지우는 자리를 .cpp 에 둔다

        const utf8* getPanelTitle() const override { return "Character Editor"; }
        /** @brief 연 캐릭터가 아니라 미저장인 소켓 · 포즈 파일에 쓴다(`CharacterEditorViewModel::collectFilesToSave`). */
        void collectFilesToSave( vector<DiskPath>& outListPath ) const override;
        /** @brief 미리보기 몸 오브젝트입니다. 외형 데이터를 읽기 전이거나 씬이 없으면 무효입니다(자동화 · 테스트). */
        GameObjectHandle getPreviewBody() const { return _previewBody; }

        /** @brief 창의 모델(상태와 명령)입니다. 피팅 결과도 모델에 올린다(`CharacterEditorViewModel::setFitResult`). */
        CharacterEditorViewModel&       getDocument() { return _document; }
        const CharacterEditorViewModel& getDocument() const { return _document; }
        const Published&                getPublished() const { return _published; }
        /** @brief 요청한 썸네일 캡처를 아직 거두지 않았으면 true 입니다 — 자동화의 끝 차단(`CharacterEditorThumbnail`)이 캡처 · 저장 사이 틈을 진행 중인 일로 본다. */
        [[nodiscard]] bool isThumbnailCapturePending() const { return _thumbnailCaptureTicket != 0; }

    protected:
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

        /** @brief 집기 표면(과 그 표면이 쥔 `Keep` 메시)을 놓고 기반이 미리보기를 놓습니다. */
        void onPanelClosed() override;

        /** @brief 소켓 표를 고쳤으면 경로 칸의 자리에 쓴다 — 칸이 연 문서가 아니면 다른 이름 저장이고 기반이 열린 경로를 옮긴다. 고치지 않았으면 소켓 파일을 쓰지 않아 연 문서 그대로다. */
        string getSaveAssetPath() const override;

        /** @brief 저장 자리인 소켓 경로 칸에서 연 문서를 가리키던 칸을 새 자리로 고친다. */
        void onAssetMoved( string_view oldPath, string_view newPath ) override;
        bool canSaveDocument() const override { return isDocumentLoadFailed() == false && _document.isUnsaved(); }

        /** @brief 소켓 · 포즈 · 몸 데이터 파일이 미저장이면 true 입니다. 파일마다 저장 지점(편집 단계 번호)을 두어 창 스택 판 번호로는 알 수 없다(닫기 확인 · 종료 확인 · 제목 표시가 이 값까지 본다). */
        bool hasUnsavedEditsOutsideStack() const override;

        /**
         * @brief 파일이 모두 깨끗하면 창 스택 저장 지점을 지금 판으로 따라 찍습니다.
         * @details 창 스택에는 파일 여럿 · 외형 선택(프리셋은 따로 저장한다) · 미리보기 씬 편집이 함께 오른다. 몸 데이터만 저장하거나 한 파일을 다시 읽어 모두 깨끗해져도
         *          스택 판 번호는 저장 지점이 아니어서, 저장할 것이 없는데(`canSaveDocument`) 미저장으로 남았다. 언리얼 에셋 편집기도 창의 dirty 를 패키지 dirty 로 본다.
         */
        void syncDocumentDirty() override;

        /** @brief "Don't Save" — 소켓과 몸 데이터 셋을 마지막으로 읽거나 저장한 상태로 돌립니다. 외형 선택은 파일 문서가 아니라(프리셋 저장은 따로 누른다) 건드리지 않습니다. */
        void revertDocument() override;

        /** @brief 소켓 파일(`*.sockets.xml`)만 문서로 받습니다. */
        bool canAcceptDocumentPath( string_view assetPath ) const override;

        /** @brief 미리보기 씬을 만든 직후 — 카메라를 몸 높이에 맞추고 몸 핸들을 비웁니다(다음 그리기의 `syncPreviewBody` 가 세운다). */
        void populatePreviewScene( Scene& scene ) override;

        /** @brief 맞춤(F)과 창을 처음 열 때의 카메라가 담을 구입니다. */
        bool findPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override;

        /** @brief 기본 정책에 플레이를 더합니다 — 몸의 애니메이터가 `onBeginPlay` 에서 스켈레톤 유닛에 붙어야 클립이 포즈를 낸다. */
        ScenePreviewPolicy getPreviewPolicy() const override;

    private:
        /**
         * @brief 편집 모델이 끄는 구간을 쥘지 읽는 함수입니다(`CharacterEditorViewModel` 생성자로 넘긴다). ImGui 활성 항목 · 기즈모 끌기 · 몸 표면 층 끌기를 함께 본다.
         * @details 기즈모 끌기는 ImGui 항목이 아니라 위젯 상태만으로는 끌기 한 번이 프레임마다 단계가 된다. 언리얼이 기즈모를 누를 때 트랜잭션을 열고 놓을 때 닫는 자리다.
         */
        EditInteraction readEditInteraction() const;
        /** @brief 문서(소켓 파일 @p path)를 읽습니다. 경로는 기반이 정한다(포커스 · 열린 문서 · `getDefaultDocumentPath`). */
        ToolAssetLoadResult loadDocument( string_view path ) override;
        /** @brief 처음 열 문서입니다. 팩 데이터가 채운 경로 칸의 소켓 파일입니다. */
        string getDefaultDocumentPath() const override;
        /** @brief 미리보기 탭(뷰포트)을 그립니다. 외형 데이터를 읽기 전이면 안내 글입니다. */
        void drawPreviewTab();
        /**
         * @brief 미리보기 몸의 애니메이션 재생 줄을 그립니다 — 클립 콤보(팩 데이터의 클립 폴더), 반복, Play · Stop. 재생 여부는 모은 값(`PreviewViewState`)이다.
         * @details 재생 중이면 미리보기 씬의 틱이 포즈를 낸다. 몸을 다시 입혀도(체형 · 장비 변경) 재생은 이어진다 — 스켈레톤이 같은 외형이면 같은 클립이 그대로 맞는다.
         */
        void drawAnimationControls();
        /**
         * @brief 미리보기 탭의 값을 모읍니다(`_previewState`) — 몸 · 애니메이터 유무, 조립 수, 재생 여부, 소켓 축 · 관통 점 · 집기 윤곽 선, 새 피팅 결과 올리기, 제약 리그 맞추기.
         * @details 제약 리그 단추는 이 모으기 뒤에 그리므로 단추를 바꾼 값은 다음 프레임의 모으기가 몸에 건다.
         */
        void gatherPreview();
        /** @brief 고른 클립을 미리보기 몸에서 재생합니다(반복은 `_bClipLoop`). 몸 · 애니메이터가 없거나 재생하지 못하면 false 입니다. */
        [[nodiscard]] bool playPreviewClip();
        /** @brief 미리보기 몸의 재생을 멈춥니다. */
        void stopPreviewClip();
        /** @brief 미리보기 몸 오브젝트입니다(핸들 `_previewBody` 를 푼다, 없으면 nullptr). Model 파일만 쓴다. */
        GameObject* resolvePreviewBody() const;
        /** @brief 몸 동작 미리보기 명령을 미리보기 몸(핸들 `_previewBody`)에 적용합니다 — View 는 값만 보낸다. */
        void postBodyPreview( const BodyCustomizationViewModel::PreviewCommand& command );
        /** @brief 몸 오브젝트를 세우고, 외형 선택이나 외형 데이터가 바뀌었으면 다시 입힙니다. */
        void syncPreviewBody();
        /** @brief 소켓 파일의 소켓 축(편집 중 정의를 몸의 지금 포즈에 얹은 자리)을 선 값으로 모읍니다. 고른 소켓은 길고 밝다. 풀지 못하면 상태 줄에 알린다. */
        void gatherSocketAxes( const GameObject& body );
        /**
         * @brief 미리보기 기즈모를 고른 소켓의 월드 자리에 놓고, 기즈모로 옮긴 만큼을 소켓 데이터로 바꿉니다.
         * @details 표시 오브젝트(SceneComponent 하나)를 소켓 자리에 놓고 창 선택에 올린다. 다음 그리기에 그 월드 변환이 놓은 값과 다르면 기즈모가 옮긴 것이다 —
         *          부모 월드의 역으로 로컬을 구해 소켓 파일의 부모 기준 변환에 넣는다(끄는 동안은 한 되돌리기 단계). 프리뷰 오브젝트만 움직이지 않는다 — 다음 그리기는 모델 값으로 다시 놓는다.
         *          고른 소켓이 없거나 자리를 못 구하면 표시 오브젝트를 지운다.
         */
        void syncPreviewGizmo();
        /** @brief 고른 소켓의 월드 자리(로컬 × 부모 본 × 몸 월드, 지금 포즈)와 그 부모의 월드 자리입니다. 소켓 · 부모를 못 찾으면 false 입니다. 같은 프레임에 `gatherPreview` 가 먼저 옮긴 포즈(`_socketFrame`)를 쓴다. */
        [[nodiscard]] bool findSocketGizmoFrame( const GameObject& body, float4x4& outWorld, float4x4& outParentWorld ) const;
        /** @brief 자동화가 기즈모 가운데를 끌 수 있게 그 화면 자리를 표시(`charactereditor.gizmoCenter`)로 남깁니다. */
        void recordGizmoMark();
        /** @brief 피팅이 찾은 관통 점(`FitPenetration::_listPoint`, 바인드 공간)을 몸의 월드 변환으로 옮겨 빨간 십자 선 값으로 모읍니다. 관통이 없으면 비어 있다. */
        void gatherPenetrationPoints( const GameObject& body );
        /**
         * @brief 제약 리그 미리보기를 몸에 맞춥니다 — 켜 두었으면 몸 오브젝트에 후처리 리그(`PoseModifierComponent`)를 얹어 팩 데이터의 리그를 돌리고(스트라이드 워핑 · 양손 IK 같은 것이 클립 위에 걸린다),
         *        껐으면 리그를 끈다. 리그 경로가 없는 게임(`CharacterEditorPaths::_rigPath` 가 빔)에서는 부르지 않는다.
         */
        void syncRigPreview( GameObject& body );
        /** @brief 미리보기 씬의 매니저입니다. 씬이 없으면 nullptr 입니다. */
        GameObjectManager* findPreviewManager() const;
        void               drawFileRow();
        void               drawSocketTab();
        void               drawSocketList();
        void               drawSocketIssues(); ///< 소켓 표의 검사 결과(이름 겹침 · 없는 부모 …)
        void               drawSocketDetail( const SocketDef& socket );
        void               drawSkeletonTab();
        void               drawBoneNode( uint32 boneIndex );
        void               drawAppearanceTab();
        /** @brief 몸 탭(슬롯 숨김 · 몸 채널과 매핑 · 염색 구간 · 피부 층 · 몸 동작 미리보기)을 그립니다 — ViewModel(`BodyCustomizationViewModel`)이 모은 상태만 읽는다. */
        void drawBodyTab();
        void drawSkinLayerRows( const BodyCustomizationViewState& state );
        void drawBodyDynamicsPreview( const BodyCustomizationViewState& state );
        /** @brief 몸 탭의 상태를 모읍니다(`BodyCustomizationViewModel::gather` 에 미리보기 몸을 넘긴다). */
        void gatherBodyTab();
        /** @brief 몸 데이터 파일의 저장 · 되돌리기 줄입니다(채널 매핑 · 프로필 · 구간 세 파일). */
        void drawBodyDataRow();
        /** @brief 채널 표 — 값 · 매핑과, 매핑된 채널의 축 범위 편집 · 매핑이 없는 채널의 축 더하기 · 받지 않음 선언(`*.bodyshape.xml`). */
        void drawBodyChannelRows( const BodyCustomizationViewState& state );
        /** @brief 구간 표 — 별칭 · 묶음 · 염색 여부 편집, 뷰포트에서 집기, 드라이브 강조(`itemvisuals.xml`). */
        void drawBodySectionRows( const BodyCustomizationViewState& state );
        /** @brief 몸 프로필 편집 — 지글 물성 · 주름 · 체액 경로(`bodyprofiles.xml`). */
        void drawBodyProfileRows( const BodyCustomizationViewState& state );
        /**
         * @brief 미리보기 탭의 뷰포트에서 몸 표면 집기를 받습니다 — 구간 고르기(별칭 대응)와 배치 층 옮기기(끄는 동안 한 되돌리기 단계), 강조 구간 · 집은 자리 표시.
         * @details 몸 탭에서 집기를 켜고 미리보기 탭에서 누른다(뷰포트는 한 탭이다). 기즈모가 마우스를 쥐었으면 받지 않는다. Esc 가 끈다.
         *          집기 · 윤곽은 몸과 부품 오브젝트(`collectPickObjects`)를 지금 포즈로 스키닝한 표면(`BodySurfacePick`)으로 한다. 구간 고르기는 부품까지, 층 배치는 몸 피부만 본다.
         *          윤곽 선은 모은 값(`PreviewViewState::_listPickLine`)이고, 누른 자리는 광선으로 `pickBodySurface` 에 넘긴다.
         */
        void drawBodyPickOverlay();
        /** @brief 강조 구간 · 고른 구간의 윤곽과 집은 자리 십자를 선 값으로 모으고, 집기 정점 수를 게시합니다. */
        void gatherBodyPickOutline( const GameObject& body );
        /** @brief 뷰포트를 누른 광선 @p ray 로 몸 표면을 집습니다 — 층 배치 중이면 그 층을 옮기고(한 되돌리기 단계), 아니면 맞은 구간을 고른다. */
        void pickBodySurface( const Ray& ray );
        /**
         * @brief 배치 집기 층이 지우기 · 옮기기 · 되돌리기 · 다시 읽기로 다른 층이 됐으면 집기를 끝냅니다.
         * @details 층에는 고정 ID 가 없어 번호와 함께 잡아 둔 층 이름과 견준다. 같은 층을 두 번 넣은 사본끼리 자리가 바뀐 것은 못 가린다.
         */
        void dropStalePickLayer();
        /** @brief 집기 오브젝트 — 몸(첫 것)과 외형 조립이 스폰한 부품 오브젝트(옷 · 머리카락 · 소켓 부품)입니다. */
        void collectPickObjects( const GameObject& body, vector<const GameObject*>& outListObject );
        void drawAppearanceDataRow();
        void drawSelectionHeader( const AppearanceSelection& selection );
        void drawSlotRows( const AppearanceSelection& selection );
        void drawCustomizationRows( const AppearanceSelection& selection );
        /**
         * @brief 꾸미기 스키마(`CustomizationSchema`)의 매개변수마다 슬라이더 · 색 · 고르기를 그립니다 — 카테고리(체형 · 얼굴 · 염색 …)로 가르고, 조건이 맞지 않는 매개변수는 숨깁니다.
         * @details 끄는 동안(`_bCustomizationActive`)은 미리보기 몸을 다시 입히지 않는다 — 피팅은 무거워서 놓을 때 한 번 푼다(설계 문서 단계 5). 스키마는 모델이 고른다
         *          (`CharacterEditorViewModel::findCustomizationSchema` — 선택의 것, 비었으면 기준 프리셋의 것). 스키마가 없으면(데이터를 읽기 전, 프리셋에 스키마가 없음) 이미 있는 값만 숫자로 보인다(`drawCustomizationRows`).
         */
        void drawCustomizationSliders( const AppearanceSelection& selection );
        /** @brief 미리보기 몸의 지금 모습 캡처를 요청합니다(`pollThumbnailCapture` 가 받아 같은 이름 프리셋의 썸네일 슬롯에 넣는다). 프리셋을 먼저 저장해야 합니다. */
        void saveThumbnail();
        /** @brief 요청한 캡처가 끝났으면 그 PNG 바이트(`EditorPreviewViewport::takeImagePNGBytes` 에 요청 표로 — 파일을 거치지 않는다)를 문서에 넘깁니다(`CharacterEditorViewModel::attachThumbnail`). */
        void pollThumbnailCapture();
        void drawExplanation();
        void drawFitCheck();
        void drawPresetRow();
        void drawDataPresetRow();
        /** @brief 창 스택의 되돌리기 · 다시 하기 단추입니다(탭마다 따로 두지 않는다 — Ctrl+Z · History 창과 같은 길). */
        void drawHistoryRow();

    private:
        CharacterEditorViewModel       _document;                 ///< 상태와 명령. 이 패널은 그리기와 미리보기 동기화만 한다
        vector<int32>                  _listBoneFirstChild;       ///< 본 트리: 본마다 첫 자식(없으면 -1). 그리기마다 `drawSkeletonTab` 이 저장 공간을 다시 쓰며 채운다
        vector<int32>                  _listBoneNextSibling;      ///< 본 트리: 본마다 다음 형제(없으면 -1)
        string                         _newName;                  ///< 새 소켓 · 칸 이름 입력칸
        string                         _renameBuffer;             ///< 고른 소켓의 새 이름 입력칸
        uint8                          _bClipLoop;                ///< 고른 클립을 반복 재생하는지
        GameObjectHandle               _previewBody;              ///< 미리보기 씬의 몸 오브젝트
        uint32                         _previewBodyRevision;      ///< 몸에 마지막으로 입힌 외형 선택의 세대(`AppearanceEditModel::getRevision`)
        uint32                         _previewDatabaseRevision;  ///< 몸에 마지막으로 입힌 외형 데이터의 세대(`AppearanceDatabase::getRevision`)
        uint8                          _bPreviewBodyDressed  : 1; ///< 몸에 한 번이라도 입혔다 — 세대가 같아도 첫 입히기는 한다
        uint8                          _bCustomizationOpen   : 1; ///< 꾸미기 머리글이 펼쳐져 있다 — 뷰포트가 슬라이더 몇 줄 자리를 남긴다
        uint8                          _bCustomizationActive : 1; ///< 꾸미기 슬라이더를 끄는 중이다(`drawCustomizationSliders`) — 미리보기 몸 다시 입히기를 놓을 때까지 미룬다
        uint8                          _bGizmoPlaced         : 1; ///< `_placedGizmoWorld` 가 유효하다
        uint8                          _bBodyPicking         : 1; ///< 뷰포트 몸 표면 집기가 켜져 있다(몸 탭이 켜고 미리보기 탭이 받는다)
        uint8                          _bBodyPickDrag        : 1; ///< 배치 층을 끄는 중이다(놓으면 되돌리기 단계를 끊는다)
        uint8                          _bBodyPickShown       : 1; ///< `_bodyPickMarker` 가 유효하다
        uint32                         _seenFitRevision;          ///< 확인 표시에 올린 피팅 결과의 세대(`CharacterAppearanceComponent::getFitResultRevision`)
        EditorPreviewGizmo             _gizmo;                    ///< 고른 소켓의 기즈모(`syncPreviewGizmo`)
        GameObjectHandle               _gizmoProxy;               ///< 기즈모가 잡는 미리보기 씬의 표시 오브젝트 — 소켓의 월드 자리에 놓는다
        float4x4                       _placedGizmoWorld;         ///< 지난 그리기에 표시 오브젝트를 놓은 월드 변환 — 달라졌으면 기즈모가 옮긴 것이다
        uint8                          _bRigPreview;              ///< 제약 리그를 미리보기 몸에 켠다(`syncRigPreview`)
        Published                      _published;                ///< 감시 값이 읽는 게시 값
        PreviewViewState               _previewState;             ///< 미리보기 탭의 이번 프레임 값(`gatherPreview` — 벡터 저장소를 다시 쓴다)
        BodyCustomizationViewState     _bodyState;                ///< 몸 탭의 상태(그리기마다 `gather` — 벡터 저장소를 다시 쓴다)
        uint32                         _bodyHighlightDrive;       ///< 강조할 드라이브의 `_listDrive` 번호(무효면 강조 없음)
        optional<uint32>               _bodySelectedSection;      ///< 고른 구간 줄(뷰포트에서 집었거나 표에서 눌렀다). 고르지 않았으면 비어 있다.
        uint32                         _bodyPickLayer;            ///< 배치 집기 중인 층 번호(무효면 구간 고르기)
        hashed_string                  _bodyPickLayerID;          ///< 그 층의 이름. 번호가 다른 층을 가리키게 되면 집기를 끝낸다(`dropStalePickLayer`)
        float3                         _bodyPickMarker;           ///< 마지막으로 집은 월드 자리
        RealCountdown                  _bodyStepTimer;            ///< 동작 태그 시험의 다음 걸음까지 남은 시간
        vector<const GameObject*>      _pickObjectScratch;        ///< 집기 오브젝트 목록(`collectPickObjects`) — 프레임마다 저장 공간을 다시 쓴다
        vector<GameObjectHandle>       _pickPartScratch;          ///< 외형 조립이 스폰한 부품 핸들(`collectPickObjects`)
        vector<BodySurfacePick>        _pickSurfaceScratch;       ///< 광선 집기 표면(정점 목록이 표면마다 크다) — 저장 공간과 스키닝 결과를 다시 쓴다
        vector<BodySurfacePick>        _outlineSurfaceScratch;    ///< 구간 윤곽 표면. 칸 순서 · 정점 마스크가 집기와 달라 나눠 둔다(같이 쓰면 서로의 칸을 덮어 다시 스키닝한다)
        string                         _socketResolveError;       ///< 미리보기가 지난 프레임에 상태 줄에 올린 소켓 풀기 오류(풀리면 지운다)
        unique_ptr<SocketPreviewFrame> _socketFrame;              ///< 미리보기 몸의 포즈 뼈 배열과 푼 소켓 표(`gatherPreview` 가 포즈를 옮기고 `gatherSocketAxes` · `findSocketGizmoFrame` 이 쓴다)
        string                         _thumbnailCapturePreset;   ///< 그 캡처를 붙일 프리셋 이름
        uint32                         _thumbnailCaptureTicket;   ///< 그 캡처 요청의 표(`EditorPreviewViewport::requestImagePNGBytes`), 요청이 없으면 0
    };
} // namespace sw::editor

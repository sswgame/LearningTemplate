/**
 * @file CharacterPreviewViewModel.h
 * @brief 캐릭터 편집 창의 미리보기 ViewModel 입니다 — 미리보기 씬의 몸 · 소켓 기즈모 대리 · 제약 리그를 세우고 맞추고, 그릴 값(소켓 축 · 관통 점 · 집기 윤곽 · 몸 탭 상태)을 모으고,
 *        클립 재생 · 몸 동작 미리보기 · 몸 표면 집기 · 프리셋 썸네일 명령을 받습니다(ImGui 없음).
 * @details 편집 상태(소켓 · 외형 · 팩 데이터)는 문서 모델(`CharacterEditorViewModel`)의 것이고 이 형식은 그것을 씬에 비춘다. 씬은 창의 것이라 부를 때마다 받는다 — 창을 닫았다 열면 새 씬이다(`resetGameObjects`).
 *          - 미리보기 몸: 몸 오브젝트 하나(`SkeletalMeshComponent` + `CharacterAppearanceComponent`)를 세우고, 외형 선택이 바뀔 때마다 `CharacterAppearanceComponent::previewSelection` 으로
 *            문서의 외형 데이터(`AppearanceDatabase`)를 입힌다. 게임 서비스(메인 씬의 것)는 보지 않는다. 선택에 기준 프리셋이 없으면 팩 데이터의 `previewPreset` 위에 입힌다.
 *          - 그리는 차례: `syncPreviewBody` → `gatherPreview` → (리그 단추) → `syncPreviewGizmo` → 그리기 → 집기 명령.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/World/Character/Fit/BodySurfacePick.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodyCustomizationViewModel.h"

namespace sw
{
    class GameObject;
    class Scene;
    struct Ray;
} // namespace sw

namespace sw::editor
{
    // NOLINTNEXTLINE(cppcoreguidelines-virtual-class-destructor): 정의는 final 이다 — 앞 선언에는 final 이 실리지 않아 검사가 이 줄을 따로 짚는다
    class CharacterEditorViewModel;
    class EditorPreviewViewport;
    class EditorSelectionSubsystem;
    class SocketPreviewPose;

    /** @class CharacterPreviewViewModel @brief 파일 머리말 참고. */
    class CharacterPreviewViewModel
    {
    public:
        /**
         * @brief 미리보기 탭이 이번 프레임에 그릴 값입니다(`CharacterPreviewViewModel::gatherPreview` 가 씬을 읽어 모은다). View 는 이 값만 그린다.
         * @details 선은 월드 선분 값(`EditorVisualizerLine`)이라 뷰포트 시각화와 같은 그리기(`EditorViewportVisualizer::drawLines`)를 쓴다.
         */
        struct State
        {
            vector<EditorVisualizerLine> _listSocketAxisLine;   ///< 소켓 파일의 소켓 축(고른 소켓은 길고 밝다)
            vector<EditorVisualizerLine> _listPenetrationLine;  ///< 피팅 관통 점의 십자(점마다 셋)
            vector<EditorVisualizerLine> _listPickLine;         ///< 몸 집기 — 강조 구간 윤곽과 집은 자리 십자
            uint32                       _assembleCount{ 0 };   ///< 미리보기 몸이 외형을 조립한 수
            uint32                       _pickVertexCount{ 0 }; ///< 집기 오브젝트(몸 + 부품) 메시의 정점 수 합
            bool                         _bHasBody{ false };
            bool                         _bHasAnimator{ false };
            bool                         _bClipPlaying{ false }; ///< 몸이 고른 클립을 재생 중이다
        };

        /**
         * @class BodyPicking
         * @brief 미리보기 뷰포트의 몸 표면 집기입니다 — 켬 · 배치 중인 층 · 끌기 상태와, 집기 · 윤곽에 쓰는 표면을 듭니다. 몸 탭이 켜고 미리보기 탭이 받는다.
         * @details 맞은 자리를 외형 데이터에 쓰거나 구간 줄로 바꾸는 일은 `CharacterPreviewViewModel::pickBodySurface` 가 한다.
         */
        class BodyPicking
        {
        public:
            BodyPicking();

            /** @brief 집기가 켜져 있으면 true 입니다(구간 고르기 · 층 배치). */
            bool isActive() const { return _bActive == SW_TRUE; }
            /** @brief 배치 중인 층의 번호입니다. 구간 고르기거나 꺼져 있으면 비어 있습니다. */
            optional<uint32> getPlacedLayer() const { return _placedLayer.has_value() ? optional<uint32>{ _placedLayer->_index } : nullopt; }
            /** @brief 배치 층을 끄는 중이면 true 입니다 — 편집 모델이 되돌리기 한 구간으로 쥔다. */
            bool isDragging() const { return _bDragging == SW_TRUE; }
            /** @brief 표면을 맞힌 집기 수입니다(감시 값). */
            uint32 getHitCount() const { return _hitCount; }

            /** @brief 구간 고르기 집기를 켭니다. */
            void startSection();
            /** @brief 층 @p layerIndex(이름 @p layer)의 배치 집기를 켭니다. */
            void startLayer( uint32 layerIndex, const hashed_string& layer );
            /** @brief 집기를 끕니다. 끄는 중이던 배치도 끝난다(다음 그리기의 `flushEdits` 가 한 단계로 올린다). */
            void stop();
            /** @brief 배치 끌기를 끝냅니다(단추를 놓았다). 집기는 켜 둔다. */
            void endDrag() { _bDragging = SW_FALSE; }
            /**
             * @brief 배치 중인 층이 지우기 · 옮기기 · 되돌리기 · 다시 읽기로 @p listLayer 의 다른 층이 됐으면 집기를 끝냅니다.
             * @details 층에는 고정 ID 가 없어 번호와 함께 잡아 둔 층 이름과 견준다. 같은 층을 두 번 넣은 사본끼리 자리가 바뀐 것은 못 가린다.
             */
            void dropStaleLayer( const vector<SkinLayerValue>& listLayer );
            /** @brief 표면과 그 표면이 쥔 `Keep` 메시를 놓습니다(닫힌 창은 모으기가 돌지 않는다). */
            void releaseSurfaces();

            /** @brief 강조 구간 · 고른 구간 @p selectedSection 의 윤곽과 집은 자리 십자를 @p outState 의 선 값으로 모으고, 집기 정점 수를 셉니다. */
            void gatherOutline( Scene* pScene, const GameObject& body, const BodyCustomizationViewState& bodyState, optional<uint32> selectedSection, State& outState );
            /**
             * @brief 광선 @p ray 가 몸과 부품의 지금 포즈 표면(`BodySurfacePick`)에 맞은 자리를 @p outHit 에 둡니다. 구간 고르기는 부품까지, 층 배치는 몸 피부만 본다(배치면 끌기가 시작된다).
             * @return 맞은 표면입니다(다음 집기까지 유효하다). 맞지 않았거나 몸 메시가 아직 없으면 nullptr 입니다.
             */
            const BodySurfacePick* pick( Scene* pScene, const GameObject& body, const Ray& ray, BodySurfaceHit& outHit );

        private:
            /** @brief 배치 중인 층입니다. 번호가 다른 이름의 층을 가리키게 되면 집기를 끝낸다(`dropStaleLayer`). */
            struct PlacedLayer
            {
                uint32        _index{ 0 };
                hashed_string _layer{};
            };

            /** @brief 집기 오브젝트 — 몸(첫 것)과 외형 조립이 스폰한 부품 오브젝트(옷 · 머리카락 · 소켓 부품)를 `_listObject` 에 담습니다. */
            void collectObjects( Scene* pScene, const GameObject& body );

        private:
            vector<const GameObject*> _listObject;         ///< 집기 오브젝트 목록(`collectObjects`) — 프레임마다 저장 공간을 다시 쓴다
            vector<GameObjectHandle>  _listPart;           ///< 외형 조립이 스폰한 부품 핸들(`collectObjects`)
            vector<BodySurfacePick>   _listSurface;        ///< 광선 집기 표면(정점 목록이 표면마다 크다) — 저장 공간과 스키닝 결과를 다시 쓴다
            vector<BodySurfacePick>   _listOutlineSurface; ///< 구간 윤곽 표면. 칸 순서 · 정점 마스크가 집기와 달라 나눠 둔다(같이 쓰면 서로의 칸을 덮어 다시 스키닝한다)
            optional<PlacedLayer>     _placedLayer;        ///< 비었으면 구간 고르기
            optional<float3>          _marker;             ///< 마지막으로 집은 월드 자리
            uint32                    _hitCount;           ///< 표면을 맞힌 집기 수
            uint8                     _bActive   : 1;
            uint8                     _bDragging : 1; ///< 배치 층을 끄는 중이다(놓으면 되돌리기 단계를 끊는다)
        };

        /** @brief @p document 는 창의 문서 모델이다(이것보다 오래 산다). */
        explicit CharacterPreviewViewModel( CharacterEditorViewModel& document );
        ~CharacterPreviewViewModel(); // `SocketPreviewPose` 는 앞 선언이라 `unique_ptr` 가 지우는 자리를 .cpp 에 둔다
        CharacterPreviewViewModel( const CharacterPreviewViewModel& )            = delete;
        CharacterPreviewViewModel& operator=( const CharacterPreviewViewModel& ) = delete;

        // --- 씬 동기화 ---
        /** @brief 씬을 새로 만든 직후 앞 씬의 핸들(몸 · 기즈모 대리)을 비웁니다. 몸은 다음 `syncPreviewBody` 가 세웁니다. */
        void resetGameObjects();
        /** @brief 몸 오브젝트를 세우고, 외형 선택이나 외형 데이터가 바뀌었으면 다시 입힙니다. @p bDeferApply(슬라이더를 끄는 중)면 다시 입히기를 미룹니다(첫 입히기는 한다). */
        void syncPreviewBody( Scene* pScene, bool bDeferApply );
        /**
         * @brief 미리보기 탭의 값을 모읍니다(`getState`) — 몸 · 애니메이터 유무, 조립 수, 재생 여부, 소켓 축 · 관통 점 · 집기 윤곽 선, 새 피팅 결과 올리기, 제약 리그 맞추기.
         * @details 제약 리그 단추는 이 모으기 뒤에 그리므로 단추를 바꾼 값은 다음 프레임의 모으기가 몸에 건다.
         */
        void gatherPreview( Scene* pScene );
        /**
         * @brief 미리보기 기즈모를 고른 소켓의 월드 자리에 놓고, 기즈모로 옮긴 만큼을 소켓 데이터로 바꿉니다.
         * @details 표시 오브젝트(SceneComponent 하나)를 소켓 자리에 놓고 창 선택 @p selection 에 올린다. 다음 그리기에 그 월드 변환이 놓은 값과 다르면 기즈모가 옮긴 것이다 —
         *          부모 월드의 역으로 로컬을 구해 소켓 파일의 부모 기준 변환에 넣는다(끄는 동안은 한 되돌리기 단계). 프리뷰 오브젝트만 움직이지 않는다 — 다음 그리기는 모델 값으로 다시 놓는다.
         *          고른 소켓이 없거나 자리를 못 구하면 표시 오브젝트를 지운다.
         */
        void syncPreviewGizmo( Scene* pScene, EditorSelectionSubsystem& selection );
        /** @brief 몸 탭의 상태를 모읍니다(`getBodyState`). 고른 구간 · 강조 드라이브는 줄이 바뀌어도 같은 것을 가리키게 다시 찾는다. */
        void gatherBodyTab( Scene* pScene );

        const State&                      getState() const { return _state; }
        const BodyCustomizationViewState& getBodyState() const { return _bodyState; }
        /** @brief 고른 소켓에 기즈모 표식을 놓았으면 true 입니다. */
        bool isGizmoPlaced() const { return _bGizmoPlaced == SW_TRUE; }
        /** @brief 기즈모 표식의 월드 자리입니다(`isGizmoPlaced` 일 때만 뜻이 있다). */
        float3 getGizmoPosition() const { return _placedGizmoWorld.getTranslation(); }

        // --- 미리보기 명령(기록하지 않는다) ---
        /** @brief 고른 클립을 미리보기 몸에서 재생합니다. 몸 · 애니메이터가 없거나 재생하지 못하면 false 입니다. */
        [[nodiscard]] bool playPreviewClip( Scene* pScene, bool bLoop );
        /** @brief 미리보기 몸의 재생을 멈춥니다. */
        void stopPreviewClip( Scene* pScene );
        /** @brief 몸 동작 미리보기 명령을 미리보기 몸에 적용합니다 — View 는 값만 보낸다. */
        void postBodyPreview( Scene* pScene, const BodyCustomizationViewModel::PreviewCommand& command );
        /** @brief 제약 리그를 미리보기 몸에 켜 두었으면 true 입니다. 리그를 얹지 못하면 스스로 꺼진다(까닭은 상태 줄). */
        bool isRigPreviewEnabled() const { return _bRigPreview == SW_TRUE; }
        void setRigPreviewEnabled( bool bEnabled ) { _bRigPreview = bEnabled ? SW_TRUE : SW_FALSE; }

        // --- 몸 표면 집기(몸 탭이 켜고 미리보기 탭이 받는다) ---
        const BodyPicking& getPicking() const { return _picking; }
        BodyPicking&       getMutablePicking() { return _picking; }
        /** @brief 배치 중인 층이 외형 선택에서 다른 층이 됐으면 집기를 끝냅니다(`BodyPicking::dropStaleLayer`). */
        void dropStalePickLayer();
        /**
         * @brief 뷰포트를 누른 광선 @p ray 로 몸 표면을 집습니다 — 층 배치 중이면 그 층을 옮기고(한 되돌리기 단계), 아니면 맞은 구간을 고른다.
         */
        void pickBodySurface( Scene* pScene, const Ray& ray );
        /** @brief 강조할 드라이브의 `BodyCustomizationViewState::_listDrive` 번호입니다(무효면 강조 없음). */
        uint32 getHighlightDrive() const { return _bodyHighlightDrive; }
        void   setHighlightDrive( uint32 driveRow ) { _bodyHighlightDrive = driveRow; }
        /** @brief 고른 구간 줄입니다(뷰포트에서 집었거나 표에서 눌렀다). 고르지 않았으면 비어 있습니다. */
        optional<uint32> getSelectedSection() const { return _bodySelectedSection; }
        void             selectSection( uint32 sectionRow ) { _bodySelectedSection = sectionRow; }

        // --- 프리셋 썸네일 ---
        /** @brief 미리보기 몸의 지금 모습 캡처를 요청합니다(`pollThumbnailCapture` 가 받아 같은 이름 프리셋의 썸네일 슬롯에 넣는다). 프리셋을 먼저 저장해야 합니다. */
        void saveThumbnail( const EditorPreviewViewport& viewport );
        /** @brief 요청한 캡처가 끝났으면 그 PNG 바이트(`EditorPreviewViewport::takeImagePNGBytes` 에 요청 표로 — 파일을 거치지 않는다)를 문서에 넘깁니다(`CharacterEditorViewModel::attachThumbnail`). */
        void pollThumbnailCapture();
        /** @brief 요청한 썸네일 캡처를 아직 거두지 않았으면 true 입니다. */
        bool isThumbnailCapturePending() const { return _thumbnailCaptureTicket != 0; }

    private:
        /** @brief 미리보기 몸 오브젝트입니다(핸들 `_previewBody` 를 푼다, 없으면 nullptr). */
        GameObject* resolvePreviewBody( Scene* pScene ) const;
        /**
         * @brief 제약 리그 미리보기를 몸에 맞춥니다 — 켜 두었으면 몸 오브젝트에 후처리 리그(`PoseModifierComponent`)를 얹어 팩 데이터의 리그를 돌리고(스트라이드 워핑 · 양손 IK 같은 것이 클립 위에 걸린다),
         *        껐으면 리그를 끈다. 리그 경로가 없는 게임(`CharacterEditorViewModel::Paths::_rigPath` 가 빔)에서는 부르지 않는다.
         */
        void syncRigPreview( GameObject& body );
        /** @brief 고른 소켓의 월드 자리(로컬 × 부모 본 × 몸 월드, 지금 포즈)와 그 부모의 월드 자리입니다. 소켓 · 부모를 못 찾으면 false 입니다. 같은 프레임에 `gatherPreview` 가 먼저 옮긴 포즈(`_socketFrame`)를 쓴다. */
        [[nodiscard]] bool tryGetSocketGizmoFrame( const GameObject& body, float4x4& outWorld, float4x4& outParentWorld ) const;
        /** @brief 소켓 파일의 소켓 축(편집 중 정의를 몸의 지금 포즈에 얹은 자리)을 선 값으로 모읍니다. 고른 소켓은 길고 밝다. 풀지 못하면 상태 줄에 알린다. */
        void gatherSocketAxes( const GameObject& body );
        /** @brief 피팅이 찾은 관통 점(`FitReport::Penetration::_listPoint`, 바인드 공간)을 몸의 월드 변환으로 옮겨 빨간 십자 선 값으로 모읍니다. 관통이 없으면 비어 있다. */
        void gatherPenetrationPoints( const GameObject& body );

    private:
        CharacterEditorViewModel&     _document;
        State                         _state;                   ///< 미리보기 탭의 이번 프레임 값(벡터 저장소를 다시 쓴다)
        BodyCustomizationViewState    _bodyState;               ///< 몸 탭의 상태(벡터 저장소를 다시 쓴다)
        GameObjectHandle              _previewBody;             ///< 미리보기 씬의 몸 오브젝트
        GameObjectHandle              _gizmoProxy;              ///< 기즈모가 잡는 미리보기 씬의 표시 오브젝트 — 소켓의 월드 자리에 놓는다
        float4x4                      _placedGizmoWorld;        ///< 지난 그리기에 표시 오브젝트를 놓은 월드 변환 — 달라졌으면 기즈모가 옮긴 것이다
        uint32                        _previewBodyRevision;     ///< 몸에 마지막으로 입힌 외형 선택의 세대(`AppearanceEditModel::getRevision`)
        uint32                        _previewDatabaseRevision; ///< 몸에 마지막으로 입힌 외형 데이터의 세대(`AppearanceDatabase::getRevision`)
        uint32                        _seenFitRevision;         ///< 확인 표시에 올린 피팅 결과의 세대(`CharacterAppearanceComponent::MeshAssembly::_fitResultRevision`)
        uint32                        _bodyHighlightDrive;      ///< 강조할 드라이브의 `_listDrive` 번호(무효면 강조 없음)
        optional<uint32>              _bodySelectedSection;     ///< 고른 구간 줄. 고르지 않았으면 비어 있다
        BodyPicking                   _picking;
        string                        _socketResolveError;      ///< 미리보기가 지난 프레임에 상태 줄에 올린 소켓 풀기 오류(풀리면 지운다)
        unique_ptr<SocketPreviewPose> _socketFrame;             ///< 미리보기 몸의 포즈 뼈 배열과 푼 소켓 표(`gatherPreview` 가 포즈를 옮기고 `gatherSocketAxes` · `tryGetSocketGizmoFrame` 이 쓴다)
        string                        _thumbnailCapturePreset;  ///< 썸네일 캡처를 붙일 프리셋 이름
        uint32                        _thumbnailCaptureTicket;  ///< 썸네일 캡처 요청의 표(`EditorPreviewViewport::requestImagePNGBytes`), 요청이 없으면 0
        uint8                         _bPreviewBodyDressed : 1; ///< 몸에 한 번이라도 입혔다 — 세대가 같아도 첫 입히기는 한다
        uint8                         _bGizmoPlaced        : 1; ///< `_placedGizmoWorld` 가 유효하다
        uint8                         _bRigPreview         : 1; ///< 제약 리그를 미리보기 몸에 켠다(`syncRigPreview`)
    };
} // namespace sw::editor

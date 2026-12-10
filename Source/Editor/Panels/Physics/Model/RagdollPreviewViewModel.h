/**
 * @file RagdollPreviewViewModel.h
 * @brief 래그돌 미리보기 창의 모델 — 물리 에셋의 바디 표, 입힐 몸(프리팹) 경로, 미리보기 씬의 몸 놓기 · 래그돌 걸기, 충격 값 · 고른 바디 · 겹침 선 토글. ImGui 를 모릅니다.
 * @details 패널(`RagdollPreviewPanel`)은 미리보기 씬 · 뷰포트를 쥐고(`EditorPreviewPanel`) 단추 · 표 · 겹침 선을 그리기만 한다 — 계층 · 인스펙터 `Model/` 과 같은 선이다
 *          (언리얼 Physics Asset 에디터의 툴킷 상태와 뷰포트 클라이언트가 나뉜 것과 같다). 씬은 패널이 넘긴다(모델은 씬을 갖지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Common/Workspace/Selection/ListSelection.h"

#include "Engine/Physics/PhysicsBodyType.h"

#include "Foundation/Object/GameObjectHandle.h"

namespace sw
{
    struct PropertyInfo;
    struct Ray;
    struct TypeInfo;

    struct PhysicsAsset;

    class IPhysicsDebugRenderer;
    class RagdollComponent;
    enum class RagdollState : uint8;
    class Scene;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    struct PropertyShapeHandle;

    class DocumentEditRecorder;
    class ReflectedXMLDocument;

    /** @brief 물리 에셋의 바디 하나의 요약(표시용)입니다. 순서는 에셋 바디 순서이고 래그돌 바디 번호와 같다. */
    struct RagdollPreviewBodyRow
    {
        string           _bone{};
        string           _shapes{};
        string           _hitZone{};
        float32          _mass{ 0.0f };
        PhysicsJointType _jointType{ PhysicsJointType::Fixed };
    };

    /** @brief 지어진 래그돌 바디 하나의 지금 상태입니다(값만). 번호는 바디 표 줄과 같다. */
    struct RagdollPreviewBuiltBody
    {
        float32 _weight{ 0.0f };
        uint8   _bDynamic{ SW_FALSE };
    };

    /** @brief 미리보기 몸의 래그돌 상태입니다. 포인터 · 참조를 두지 않는다(MVVM 계약 — 창은 이 값만 그린다). */
    struct RagdollPreviewState
    {
        vector<RagdollPreviewBuiltBody> _listBuiltBody;
        const utf8*                     _pStateName{ "" }; ///< 래그돌 상태 이름(정적 글)
        RagdollState                    _state{};          ///< 래그돌 상태(감시 값)
        uint8                           _bHasRagdoll{ SW_FALSE };
        uint8                           _bAsleep{ SW_FALSE };
    };

    /** @brief 겹쳐 그리기 색입니다(창이 테마 토큰에서 정해 넘긴다). */
    struct RagdollPreviewOverlayColors
    {
        float4 _bone{};
        float4 _joint{};
        float4 _selectedJoint{};
    };

    /** @brief 읽은 물리 에셋 하나입니다(`RagdollPreviewViewModel::readDocument` 가 채운다). */
    struct RagdollPreviewDocument
    {
        shared_ptr<const PhysicsAsset> _pAsset{};              ///< 공유 캐시의 한 벌(표가 읽는다)
        DiskPath                       _diskPath{};            ///< 에셋의 디스크 자리. 풀지 못했으면 비어 있다
        string                         _text{};                ///< 편집 사본으로 열 원문
        uint8                          _bTextRead{ SW_FALSE }; ///< 원문을 읽었다(못 읽으면 편집 사본을 비운다)
    };

    /**
     * @class RagdollPreviewViewModel
     * @brief 래그돌 미리보기 창의 상태와 명령입니다. 파일 머리말 참고.
     */
    class RagdollPreviewViewModel : public EditorDocumentModel<RagdollPreviewDocument>
    {
    public:
        /// @brief 충격의 처음 값(N*s)입니다.
        static constexpr float32 kDefaultImpulse = 120.0f;

        RagdollPreviewViewModel();
        ~RagdollPreviewViewModel();
        RagdollPreviewViewModel( const RagdollPreviewViewModel& )            = delete;
        RagdollPreviewViewModel& operator=( const RagdollPreviewViewModel& ) = delete;

        // 문서 읽기는 기반의 `loadDocument` 다(바디 표를 다시 채우고 고른 바디를 지운다).
        /** @brief 새 미리보기 씬 @p scene 에 정적 바닥 바디를 세웁니다. 새 씬에는 몸이 없으므로 놓은 몸을 잊습니다. */
        void populateScene( Scene& scene );

        /** @brief 입력란의 몸 경로를 확정하고 다음 `syncBody` 가 몸을 다시 놓게 합니다(Spawn 단추). */
        void commitBodyPrefabPath();
        /** @brief 다음 `syncBody` 가 몸을 처음 자세로 다시 놓게 합니다(Reset · Reload). */
        void requestRespawn() { _spawnedPrefabPath.clear(); }
        /**
         * @brief 확정한 몸을 @p pScene 에 놓고(경로나 에셋이 바뀌었을 때만) 래그돌에 물리 에셋 @p assetPath 를 겁니다.
         * @details 에셋을 읽지 못했으면 부르는 쪽이 부르지 않는다. 실패해도 같은 경로로 매 프레임 다시 놓지 않는다(경로를 고치고 Spawn 을 다시 누른다).
         */
        void syncBody( Scene* pScene, string_view assetPath );
        /** @brief @p pScene 에 놓은 몸의 래그돌입니다. 몸이 없으면 nullptr 입니다(이 호출 안에서만 씁니다). */
        [[nodiscard]] RagdollComponent* findRagdoll( Scene* pScene ) const;
        /** @brief 래그돌로 넘기고 고른 바디(없으면 첫 바디)를 충격 값만큼 밉니다(Impulse 단추). */
        void applyImpulse( RagdollComponent& ragdoll ) const;
        /** @brief @p pScene 의 몸 래그돌 상태를 모읍니다(@p outState 를 비우고 채운다). 몸이 없으면 `_bHasRagdoll` 이 거짓입니다. */
        void gatherRagdoll( Scene* pScene, RagdollPreviewState& outState ) const;

        // 아래 명령은 미리보기 씬의 몸만 움직인다(문서가 아니라 되돌리기에 남지 않는다). 몸이 없으면 아무것도 하지 않는다.
        /** @brief 모든 바디를 동적으로 바꿉니다(몸이 넘어진다). */
        void startRagdoll( Scene* pScene ) const;
        /** @brief 래그돌로 넘기고 고른 바디를 밉니다(`applyImpulse`). */
        void applyImpulse( Scene* pScene ) const;
        /** @brief 래그돌 시작 뼈 아래만 동적으로 바꿉니다. */
        void startPartialRagdoll( Scene* pScene ) const;
        /** @brief 부분 래그돌을 끝내고 애니메이션으로 섞어 돌아갑니다. */
        void stopPartialRagdoll( Scene* pScene ) const;
        /** @brief 켠 겹쳐 그리기(뼈대 · 바디 · 관절)를 @p renderer 로 냅니다. 몸이나 물리 씬이 없으면 아무것도 하지 않습니다. */
        void drawOverlay( Scene* pScene, IPhysicsDebugRenderer& renderer, const RagdollPreviewOverlayColors& colors );

        // ------------------------------------------------------------------------------
        // 편집 — 고른 바디의 프로퍼티를 그리드가, 셰이프 크기를 뷰포트 손잡이가 고치면 그 칸만 원문에 쓴다(`ReflectedXMLDocument`).
        // ------------------------------------------------------------------------------
        /** @brief 편집 알림 창구를 겁니다(패널이 만들 때 한 번). */
        void registerDocumentEditRecorder( const DocumentEditRecorder& recorder );
        /** @brief 문서 원문입니다(되돌리기 단계). 열지 않았으면 빈 글입니다. */
        string captureText() const;
        /** @brief 되돌리기 단계의 원문을 적용합니다. 읽지 못하면 문서를 그대로 두고 false 입니다(`ReflectedXMLDocument::applyText`). */
        [[nodiscard]] bool applyText( string_view text );
        /** @brief 원문을 읽은 자리에 쓰고 다음 `syncBody` 가 몸을 다시 놓게 합니다. 쓰지 못하면 상태 줄에 까닭을 두고 false 입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer );
        /** @brief 이 에셋을 고칠 수 있으면 true 입니다. 물려받은 에셋(`_base`)은 부모와 다른 칸만 쓴다. */
        [[nodiscard]] bool isEditable() const;
        /** @brief 물려받은 부모의 에셋 id 입니다. 부모가 없으면 빈 글입니다. */
        const string& getBaseID() const;
        /** @brief 고른 바디의 그리드가 감출 칸입니다 — 부모에 있는 바디의 본(열쇠)은 바꾸면 다른 바디가 된다. */
        vector<hashed_string> collectHiddenProperties() const;
        /** @brief 고른 바디의 인스턴스와 형식입니다(그리드 대상). 없으면 nullptr 입니다. */
        void*                  editSelectedBody();
        static const TypeInfo* getBodyType();
        /** @brief 그리드가 고른 바디의 @p property 를 고쳤습니다 — 원문에 쓰고 알린다. */
        void commitBodyProperty( const PropertyInfo& property );
        /** @brief 고른 바디를 복사해 뒤에 놓고 그것을 고릅니다. 복사본의 본 이름(`<본>_copy`)은 스켈레톤의 본으로 바꿔야 선다 — 없는 본은 래그돌이 오류로 알린다. */
        void duplicateSelectedBody();
        /** @brief 고른 바디를 뺍니다. 마지막 하나는 빼지 않는다. */
        void removeSelectedBody();
        /**
         * @brief 고른 바디의 편집 중인 셰이프 크기 손잡이를 @p outListHandle 에 모읍니다(비우고 채운다). 몸이 없거나 본이 스켈레톤에 없으면 비어 있다.
         * @details 씬 뷰와 같은 선언형 모양(`PhysicsShapeDesc3D` 의 `Shape=` 메타)을 바디 자세의 틀 위에 모은다.
         */
        void gatherShapeHandles( Scene* pScene, vector<PropertyShapeHandle>& outListHandle );
        /** @brief 손잡이 @p handle 을 레이 @p ray 가 가리키는 자리로 끕니다 — 인스턴스만 고친다(끄는 동안은 원문에 쓰지 않는다). */
        void dragShapeHandle( const PropertyShapeHandle& handle, const Ray& ray );
        /** @brief 끌기를 마쳤습니다 — 고친 셰이프 목록을 원문에 쓰고 되돌리기 한 단계로 알린다. */
        void commitShapeDrag();

        const vector<RagdollPreviewBodyRow>& getBodyRows() const { return _listBodyRow; }
        /** @brief 입력란이 직접 고치는 몸 프리팹 경로입니다(Spawn 을 눌러야 적용한다). */
        string& editBodyPrefabPath() { return _bodyPrefabPath; }
        /** @brief 슬라이더가 직접 고치는 충격 값(N*s)입니다. */
        float32& editImpulse() { return _impulse; }
        /** @brief 표에서 고른 바디 번호(-1 이면 없음)입니다. 충격을 주는 바디다. */
        int32 getSelectedBody() const { return _selectedBody.get(); }
        /** @brief 바디 @p bodyIndex 를 고릅니다. 이미 골랐으면 고름을 풉니다(표 행 클릭). */
        void toggleSelectedBody( int32 bodyIndex )
        {
            if ( _selectedBody.isSelected( bodyIndex ) )
                _selectedBody.clear();
            else
                _selectedBody.select( bodyIndex );
        }

        bool& editDrawSkeleton() { return _bDrawSkeleton; }
        bool& editDrawBodies() { return _bDrawBodies; }
        bool& editDrawJoints() { return _bDrawJoints; }

    private:
        /** @brief 미리 보기 표는 래그돌과 같은 공유 캐시의 한 벌을 읽는다(사본을 읽지 않는다). */
        ToolAssetLoadResult readDocument( string_view path, RagdollPreviewDocument& outStaged, string& outStatus ) const override;
        void                applyDocument( string_view path, RagdollPreviewDocument&& staged, ToolAssetLoadResult result ) noexcept override;
        /** @brief 편집 중인 인스턴스에서 바디 표를 다시 채웁니다(고칠 수 없는 에셋은 공유 캐시의 표 그대로다). */
        void refreshBodyRows();
        /** @brief 고른 바디의 본이 지금 놓인 월드 자세입니다. 몸 · 본이 없으면 false 입니다. */
        [[nodiscard]] bool findSelectedBodyPose( Scene* pScene, float3& outPosition, quaternion& outRotation );

    private:
        unique_ptr<ReflectedXMLDocument> _pDocument;      ///< 편집 사본(원문이 정본)
        DiskPath                         _loadedDiskPath; ///< 읽은 에셋의 디스크 경로. 풀지 못했으면 비어 있다
        vector<RagdollPreviewBodyRow>    _listBodyRow;
        string                           _bodyPrefabPath;    ///< 입력란의 몸 프리팹 경로(Spawn 을 눌러야 적용한다)
        string                           _activePrefabPath;  ///< Spawn 으로 확정한 몸 프리팹 경로
        string                           _spawnedPrefabPath; ///< 미리보기 씬에 놓은 몸의 프리팹 경로(비면 아직 놓지 않았다 — Reset 도 이것을 비운다)
        string                           _spawnedAssetPath;  ///< 몸의 래그돌에 건 물리 에셋 경로
        GameObjectHandle                 _body;
        float32                          _impulse;
        ListSelection                    _selectedBody;  ///< 표에서 고른 바디 번호(-1 이면 없음)
        bool                             _bDrawSkeleton; ///< NOLINT(sw-bool-flag): 참조(`bool&`)로 넘긴다
        bool                             _bDrawBodies;   ///< NOLINT(sw-bool-flag): 참조(`bool&`)로 넘긴다
        bool                             _bDrawJoints;   ///< NOLINT(sw-bool-flag): 참조(`bool&`)로 넘긴다
    };
} // namespace sw::editor

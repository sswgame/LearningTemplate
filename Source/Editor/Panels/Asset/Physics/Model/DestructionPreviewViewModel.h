/**
 * @file DestructionPreviewViewModel.h
 * @brief 파괴 미리보기 창의 모델 — 파괴 재질 프로필(`*.destruction.xml`) 원문과 그 편집, 미리보기 씬의 파괴 대상(메시 + 곁 `.fracture`) 놓기, 충격 주기, 조각 · 떨어진 조각 수,
 *        조각 상자 · 연결을 겹쳐 그릴 선분, 대상 메시를 다시 쪼개기(원본의 임포트 예외 `fracture` 를 고쳐 다시 임포트). ImGui 를 모릅니다.
 * @details 패널(`DestructionPreviewPanel`)은 미리보기 씬 · 뷰포트를 쥐고(`EditorPreviewPanel`) 단추 · 속성 격자를 그리기만 한다 — 래그돌 미리보기(`RagdollPreviewViewModel`)와 같은 선이다
 *          (언리얼 Fracture 모드 · Geometry Collection 에디터에서 피해 임계값을 고치고 뷰포트에서 부숴 보는 자리). 씬은 패널이 넘긴다(모델은 씬을 갖지 않는다).
 *          문서는 파일 원문 그대로다 — 주석을 지키려고 원문의 그 절만 고친다. 고친 원문을 다시 읽어 프로필 규칙을 본다(틀리면 고치지 않는다).
 *          되돌리기는 문서 패널의 원문 단계다(`captureText` · `applyText`, 편집 알림은 `DocumentEditRecorder`).
 *          파괴 대상은 디스크의 프로필을 읽는다(공유 캐시) — 고친 값은 저장한 뒤 다시 놓은 대상에 듣는다(래그돌 미리보기와 같다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct BoneTransform;
    struct DestructionProfile;
    struct FractureAsset;
    struct FractureSettings;
    struct PropertyInfo;
    struct TypeInfo;

    class DestructionState;
    class DiskPath;
    class FractureComponent;
    class Scene;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    /** @brief 프로필의 절입니다 — 파일의 원소 하나이고 속성 격자의 대상 하나다(깊이별 변형 임계값 `<Strain>` 은 목록이라 따로 고친다). */
    ENUM()
    enum class DestructionProfileSection : uint8
    {
        Root = 0, ///< 루트 원소의 속성(밀도 · 물리 재질)
        Links,    ///< `<Links>` — 연결 세기 · 지지 세기
        Impact,   ///< `<Impact>` — 충격량에서 변형으로
        Debris,   ///< `<Debris>` — 파편 수명 · 예산
        Network,  ///< `<Network>` — 자세 복제 빈도
    };

    /** @brief 미리보기 대상의 지금 파괴 상태입니다. 포인터 · 참조를 두지 않는다(MVVM 계약 — 창은 이 값만 그린다). */
    struct DestructionPreviewState
    {
        uint32 _pieceCount{ 0 };              ///< 파쇄 에셋의 조각(잎) 수
        uint32 _detachedPieceCount{ 0 };      ///< 앵커에서 떨어진 조각 수(쪼개지기 전에는 0)
        uint32 _dynamicBodyCount{ 0 };        ///< 지금 움직이는 덩어리 바디 수
        uint32 _staticBodyCount{ 0 };         ///< 앵커에 붙어 서 있는 조각 바디 수
        uint8  _bHasSubject{ SW_FALSE };      ///< 미리보기 씬에 대상이 있다
        uint8  _bHasFractureData{ SW_FALSE }; ///< 대상이 파쇄 에셋을 읽었다(메시 곁에 `.fracture` 가 있다)
        uint8  _bFractured{ SW_FALSE };       ///< 대상이 쪼개졌다
    };

    /** @brief 미리보기 위에 겹쳐 그릴 선분 하나입니다(월드 — 대상은 미리보기 씬의 원점에 놓여 메시 공간과 같다). 값만 든다(MVVM 계약 — 창은 이 값만 그린다). */
    struct DestructionPreviewLine
    {
        float3 _from{};
        float3 _to{};
        uint8  _bLink{ SW_FALSE }; ///< 조각 사이의 연결 선이다(아니면 조각 상자의 모서리)
    };

    /**
     * @class DestructionPreviewViewModel
     * @brief 파괴 미리보기 창의 상태와 명령입니다. 파일 머리말 참고. 문서 읽기는 기반의 `loadDocument( 에셋 id )` 다(없는 파일은 빈 프로필로 시작한다).
     */
    class DestructionPreviewViewModel final : public EditorDocumentModel<string>
    {
    public:
        /// @brief 충격의 처음 값입니다 — 변형(기본 프로필의 깊이별 임계값 60 · 90 · 40 을 모두 넘는다) · 반경(m) · 충격량(N*s).
        static constexpr float32 kDefaultImpactStrain  = 200.0f;
        static constexpr float32 kDefaultImpactRadius  = 1.0f;
        static constexpr float32 kDefaultImpactImpulse = 60.0f;

        DestructionPreviewViewModel();
        ~DestructionPreviewViewModel();
        DestructionPreviewViewModel( const DestructionPreviewViewModel& )            = delete;
        DestructionPreviewViewModel& operator=( const DestructionPreviewViewModel& ) = delete;

        /** @brief @p assetPath 가 파괴 프로필(`*.destruction.xml`)이면 true 입니다(창이 Data 종류 가운데 이것만 문서로 받는다). */
        [[nodiscard]] static bool isProfilePath( string_view assetPath );

        // ------------------------------------------------------------------------------
        // 문서 — 프로필 원문
        // ------------------------------------------------------------------------------
        /** @brief 원문을 디스크 파일 @p diskPath 에 쓰고 다음 `syncSubject` 가 대상을 다시 놓게 합니다(새 값으로 부순다). 실패하면 상태 줄에 까닭을 두고 false 입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, const DiskPath& diskPath );
        string             captureText() const { return _text; }
        /** @brief 되돌리기 단계의 원문을 적용합니다. 읽히지 않으면 오류를 남기고 열린 원문 · 프로필을 그대로 두며 false 입니다. */
        [[nodiscard]] bool applyText( string_view text );

        /** @brief 절 @p section 의 편집 인스턴스와 형식입니다(속성 격자의 대상). */
        [[nodiscard]] void*           editSection( DestructionProfileSection section );
        [[nodiscard]] const TypeInfo* getSectionType( DestructionProfileSection section ) const;
        // 속성 격자가 절의 칸을 고친 뒤 부른다(`EditorPropertyGridTarget::_onEdited` — 절마다 하나). 그 절을 원문에 쓰고 되돌리기 이름으로 알린다. 규칙에 맞지 않으면 편집 사본을 원문으로 되돌린다.
        void commitRootProperty( const PropertyInfo& property );
        void commitLinksProperty( const PropertyInfo& property );
        void commitImpactProperty( const PropertyInfo& property );
        void commitDebrisProperty( const PropertyInfo& property );
        void commitNetworkProperty( const PropertyInfo& property );

        /** @brief 깊이별 변형 임계값입니다(깊이 0 = 루트 묶음). 더 깊은 묶음은 마지막 값을 쓴다. */
        const vector<float32>& getStrainThresholdList() const;
        /** @brief 깊이 @p depth 의 임계값을 @p value 로 둡니다(0 보다 커야 한다). 바꿨으면 원문에 쓰고 알립니다. */
        void setStrainThreshold( uint32 depth, float32 value );
        /** @brief 마지막 값을 복사해 깊이 하나를 더합니다. */
        void addStrainThreshold();
        /** @brief 마지막 깊이를 뺍니다. 하나는 남긴다(빈 표는 읽히지 않는다). */
        void removeStrainThreshold();

        // ------------------------------------------------------------------------------
        // 미리보기 — 아래 명령은 미리보기 씬의 대상만 움직인다(문서가 아니라 되돌리기에 남지 않는다)
        // ------------------------------------------------------------------------------
        /** @brief 새 미리보기 씬 @p scene 에 정적 바닥 바디를 세웁니다. 새 씬에는 대상이 없으므로 놓은 대상을 잊습니다. */
        void populateScene( Scene& scene );
        /** @brief 입력란이 직접 고치는 대상 메시 경로입니다(`.mesh` — 곁의 `.fracture` 를 부순다. Spawn 을 눌러야 적용한다). */
        string& editSubjectMeshPath() { return _subjectMeshInput; }
        /** @brief 입력란의 메시 경로를 확정하고 다음 `syncSubject` 가 대상을 다시 놓게 합니다(Spawn 단추). */
        void commitSubjectMeshPath();
        /** @brief 다음 `syncSubject` 가 대상을 온전한 채로 다시 놓게 합니다(Reset · 저장 · 앵커 바꾸기). */
        void requestRespawn() { _bRespawnPending = SW_TRUE; }
        /** @brief 확정한 메시를 @p pScene 에 파괴 대상으로 놓고(경로 · 프로필이 바뀌었거나 다시 놓기를 청했을 때만) 프로필 @p profilePath 를 겁니다. 문서를 읽지 못했으면 부르는 쪽이 부르지 않는다. */
        void syncSubject( Scene* pScene, string_view profilePath );
        /** @brief @p pScene 에 놓은 대상의 파괴 상태를 모읍니다(@p outState 를 비우고 채운다). */
        void gatherPreview( Scene* pScene, DestructionPreviewState& outState ) const;
        /** @brief 대상 가운데에 폭발 피해를 줍니다(Impact 단추 — 충격 변형 · 반경 · 충격량 칸의 값). 대상이 없거나 메시를 아직 읽지 못했으면 아무것도 하지 않습니다. */
        void applyImpact( Scene* pScene ) const;

        float32& editImpactStrain() { return _impactStrain; }
        float32& editImpactRadius() { return _impactRadius; }
        float32& editImpactImpulse() { return _impactImpulse; }
        /** @brief 바닥에 닿은 조각을 앵커로 둘지입니다(벽 · 기둥). 끄면 통째로 떨어진다(상자). 바꾸면 대상을 다시 놓는다. */
        bool isBottomAnchored() const { return _bAnchorBottom == SW_TRUE; }
        void setBottomAnchored( bool bAnchorBottom );

        // ------------------------------------------------------------------------------
        // 겹쳐 그리기 — 조각 상자와 연결 선(언리얼 Geometry Collection 의 Bone Color · Connectivity 보기 자리). 보기 상태라 되돌리기에 남지 않는다
        // ------------------------------------------------------------------------------
        uint8& editDrawPieces() { return _bDrawPieces; }
        uint8& editDrawLinks() { return _bDrawLinks; }
        /** @brief 켠 겹쳐 그리기의 선분을 @p outLines 에 모읍니다(비우고 채운다). 대상이 없거나 파쇄 에셋을 아직 읽지 못했으면 비어 있습니다. */
        void collectOverlayLines( Scene* pScene, vector<DestructionPreviewLine>& outLines ) const;
        /**
         * @brief 파쇄 에셋 @p asset 의 조각 상자 모서리(@p bPieces)와 연결 선(@p bLinks)을 @p inoutLines 끝에 더합니다.
         * @param poses 잎마다의 본 로컬 변환입니다(`FractureBaseComponent::getPiecePoses` — 조각이 날아간 자리). 비면(상태를 시작하기 전) 쪼개기 전 자리다. 사라진 조각(배율 0)은 그리지 않는다.
         * @param pState 구조 상태입니다. 시작한 상태면 끊긴 연결을 뺀다. nullptr 이면 모든 연결을 그린다.
         */
        static void appendOverlayLines( const FractureAsset& asset, vector_reference<const BoneTransform> poses, const DestructionState* pState, bool bPieces, bool bLinks,
                                        vector<DestructionPreviewLine>& inoutLines );

        // ------------------------------------------------------------------------------
        // 다시 쪼개기 — `.fracture` 는 모델 임포트의 산출물이라 직접 쓰지 않는다. 원본의 임포트 예외 `fracture` 를 고쳐 그 원본만 다시 임포트한다
        // ------------------------------------------------------------------------------
        /** @brief 다시 쪼갤 조각 수 · 시드 칸입니다(Re-fracture 를 눌러야 적용한다). */
        int32& editFracturePieceCount() { return _fracturePieceCount; }
        int32& editFractureSeed() { return _fractureSeed; }
        /**
         * @brief 대상 메시의 임포트 원본을 찾아, 지금 해석되는 쪼개기 설정(폴더 규칙 + 서술 예외)의 조각 수 · 시드만 칸의 값으로 바꿔 서술 예외에 쓰고 다시 임포트합니다.
         * @details 서술 쓰기 · 되돌리기 단계 · 다시 임포트는 인스펙터의 Import Settings 와 같은 길이다(`InspectorImportEditModel::setOverride`). 대상은 다시 놓는다 —
         *          온전한 대상은 새 `.fracture` 가 오면 스스로 다시 받는다(`FractureComponent::isFractureStale`).
         * @return 원본이 없거나(손으로 둔 메시) 규칙을 읽지 못하거나 임포터의 해석이 값을 거절하면 상태 줄에 까닭을 두고 false 입니다.
         */
        [[nodiscard]] bool rebuildFracture();
        /**
         * @brief 쪼개기 설정 @p base 의 조각 수 · 시드를 바꾼 값을 임포트 예외의 글(JSON 객체)로 만듭니다. 모든 칸을 적는다 — 예외는 규칙 값 위에 겹쳐 읽혀 기본값과 같은 칸을 빼면 규칙 값이 남는다.
         * @return 조각 수 · 시드가 1 보다 작거나 설정의 상한(`FractureSettings::isWithinLimits`)을 넘으면 그 이유입니다.
         */
        [[nodiscard]] static expected<string> makeFractureOverrideText( const FractureSettings& base, int32 pieceCount, int32 seed );

    private:
        ToolAssetLoadResult readDocument( string_view path, string& outStaged, string& outStatus ) const override;
        void                applyDocument( string_view path, string&& staged, ToolAssetLoadResult result ) noexcept override;
        /** @brief 편집 사본의 절 @p section 을 원문에 쓰고 @p pLabel 로 알립니다. 고친 원문이 프로필 규칙에 맞지 않으면 쓰지 않고 편집 사본을 원문으로 되돌린다. */
        void commitSection( DestructionProfileSection section, const utf8* pLabel );
        /** @brief 편집 사본의 깊이별 임계값을 원문의 `<Strain>` 에 쓰고 @p pLabel 로 알립니다(`commitSection` 과 같은 검사). */
        void commitStrainThresholdList( const utf8* pLabel );
        /** @brief 고친 원문 @p text 가 프로필로 읽히면 원문으로 삼고 @p pLabel 로 알립니다. 아니면 편집 사본을 지금 원문으로 되돌리고 상태 줄에 남깁니다. */
        void acceptEditedText( string text, const utf8* pLabel );
        /** @brief @p pScene 에 놓은 대상의 파괴 컴포넌트입니다. 대상이 없으면 nullptr 입니다(이 호출 안에서만 씁니다). */
        [[nodiscard]] FractureComponent* findSubject( Scene* pScene ) const;

    private:
        unique_ptr<DestructionProfile> _pProfile;            ///< 편집 사본(속성 격자가 제자리에서 고친다). 원문에서 다시 읽은 값이다
        string                         _text;                ///< 프로필 원문(문서 글 — 저장 · 되돌리기의 단위)
        string                         _subjectMeshInput;    ///< 입력란의 대상 메시 경로
        string                         _subjectMeshPath;     ///< 확정한 대상 메시 경로(비면 대상을 놓지 않는다)
        string                         _spawnedProfilePath;  ///< 놓은 대상에 건 프로필 경로
        GameObjectHandle               _subject;             ///< 놓은 대상(이름으로 다시 찾지 않는다)
        float32                        _impactStrain;        ///< 충격의 변형
        float32                        _impactRadius;        ///< 충격의 반경(m)
        float32                        _impactImpulse;       ///< 떨어진 조각에 줄 충격량(N*s)
        int32                          _fracturePieceCount;  ///< 다시 쪼갤 조각 수 칸
        int32                          _fractureSeed;        ///< 다시 쪼갤 시드 칸
        uint8                          _bDrawPieces;         ///< 조각 상자를 겹쳐 그린다(체크 상자가 주소로 고친다)
        uint8                          _bDrawLinks;          ///< 연결 선을 겹쳐 그린다
        uint8                          _bAnchorBottom   : 1; ///< 바닥에 닿은 조각을 앵커로 둔다
        uint8                          _bRespawnPending : 1; ///< 다음 `syncSubject` 가 대상을 다시 놓는다
    };
} // namespace sw::editor

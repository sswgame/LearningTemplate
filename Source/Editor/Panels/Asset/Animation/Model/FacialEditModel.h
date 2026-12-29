/**
 * @file FacialEditModel.h
 * @brief 얼굴 리그(`*.facial.xml`) 편집 모델입니다 — 표정 · 비즘 포즈 표, 고른 포즈의 타깃 가중 편집, 미리보기 머리(프리팹)에 고른 포즈나 비즘 트랙의 한 시각을 거는 일. ImGui 를 모릅니다.
 * @details 문서는 런타임 형식 `FacialRig` 하나이고 원문이 정본이다(`ReflectedXMLDocument` — 고친 칸의 글만 원문에 다시 쓴다, 래그돌 · VFX 창과 같은 길).
 *          언리얼 Pose Asset 에디터(포즈 이름 → 커브 가중)와 모프 타깃 미리보기, 유니티 블렌드셰이프 슬라이더의 자리다.
 *          미리보기는 머리의 `FacialAnimationComponent` 에 편집 중인 리그 사본을 걸고 런타임과 같은 길로 움직인다(에디터 쪽 모프 계산을 두지 않는다):
 *          표정은 `setExpressionWeight`, 비즘은 두 프레임이 같은 아주 느린 트랙을 `speakTrack` 으로 말하게 해 한 자세를 붙든다. 비즘 트랙(`*.visemes.xml`)의 한 시각도 같은 길이다.
 *          패널(`FacialPanel`)은 미리보기 씬 · 뷰포트를 쥐고 표 · 슬라이더 · 눈금자를 그리기만 한다. 씬은 패널이 넘긴다(모델은 씬을 갖지 않는다).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Base/Workspace/Selection/ListSelection.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPreviewPrefabSlot.h"

#include "Engine/Animation/Facial/VisemeTrack.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct FacialPose;
    struct PropertyInfo;
    struct TypeInfo;

    class FacialAnimationComponent;
    class FacialRig;
    class Scene;
    class SkeletalMeshComponent;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;
    class DocumentEditRecorder;
    class ReflectedXMLDocument;

    /** @brief 포즈가 든 리그의 목록입니다. */
    ENUM()
    enum class FacialPoseType : uint8
    {
        Expression, ///< 표정(`FacialRig::_listExpression` — 같은 이름의 커브가 움직인다)
        Viseme,     ///< 비즘(`FacialRig::_listViseme` — 립싱크가 이름으로 움직인다)
    };

    /** @brief 미리보기 머리에 지금 거는 것입니다. */
    ENUM()
    enum class FacialPreviewSource : uint8
    {
        Pose,  ///< 표에서 고른 포즈를 미리보기 가중치로
        Track, ///< 읽은 비즘 트랙의 문지른 시각
        Voice, ///< 음성을 말하는 중이다(`FacialAnimationComponent::speak` 가 시간을 흘린다)
    };

    /** @brief 읽은 얼굴 리그 원문 하나입니다(`FacialEditModel::readDocument` 가 채운다). */
    struct FacialDocument
    {
        DiskPath _diskPath{}; ///< 리그의 디스크 자리
        string   _text{};     ///< 편집 사본으로 열 원문
    };

    /**
     * @class FacialEditModel
     * @brief 얼굴 리그 편집 창의 상태와 명령입니다. 파일 머리말 참고.
     */
    class FacialEditModel final : public EditorDocumentModel<FacialDocument>
    {
    public:
        /** @brief 포즈 표의 한 줄입니다(표시용). 표정이 먼저, 비즘이 뒤다. */
        struct PoseRow
        {
            string         _name{};
            uint32         _targetCount{ 0 };
            uint32         _listIndex{ 0 }; ///< 자기 목록 안의 번호
            FacialPoseType _type{ FacialPoseType::Expression };
        };

        /** @brief 고른 포즈의 타깃 한 줄입니다(슬라이더가 그린다). */
        struct TargetRow
        {
            string  _target{};
            float32 _weight{ 0.0f };
        };

        FacialEditModel();
        ~FacialEditModel();
        FacialEditModel( const FacialEditModel& )            = delete;
        FacialEditModel& operator=( const FacialEditModel& ) = delete;

        // --- 문서 ----------------------------------------------------------------------------------------------------
        // 문서 읽기는 기반의 `loadDocument` 다(런타임 로더로 한 번 읽어 본 뒤 편집 사본을 연다 — 못 읽는 리그는 열지 않는다).

        /** @brief 편집 알림 창구를 겁니다(패널이 만들 때 한 번). */
        void setDocumentEditRecorder( const DocumentEditRecorder& recorder );
        /** @brief 문서 원문입니다(되돌리기 단계). 열지 않았으면 빈 글입니다. */
        string captureText() const;
        /** @brief 되돌리기 단계의 원문을 적용합니다. 읽지 못하면 문서를 그대로 두고 false 입니다. */
        [[nodiscard]] bool applyText( string_view text );
        /** @brief 원문을 읽은 자리에 씁니다. 런타임 로더가 못 읽는 글(겹친 포즈 이름)은 쓰지 않는다 — 쓰면 이 창도 그 파일을 다시 열지 못한다. 쓰지 못하면 상태 줄에 까닭을 두고 false 입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer );
        /** @brief 편집 사본이 열려 있으면 true 입니다. */
        [[nodiscard]] bool isEditable() const;
        /** @brief 물려받은 부모 리그의 에셋 id 입니다. 없으면 빈 글입니다. */
        const string& getBaseID() const;
        /** @brief 고른 포즈가 부모에게서 온 것이면 그리드가 감출 열쇠 칸(이름)입니다. 아니면 빈 이름입니다. */
        hashed_string findHiddenProperty() const;

        // --- 포즈 표 · 고름 -------------------------------------------------------------------------------------------

        const vector<PoseRow>&   getPoseRows() const { return _listPoseRow; }
        const vector<TargetRow>& getTargetRows() const { return _listTargetRow; }
        /** @brief 표에서 고른 포즈 줄(-1 이면 없음)입니다. */
        int32 getSelectedPose() const { return _selectedPose.get(); }
        /** @brief 포즈 줄 @p rowIndex 를 골라 미리보기에 겁니다. 이미 골랐으면 고름을 풉니다(표 행 클릭). */
        void togglePose( int32 rowIndex );
        /** @brief 고른 포즈의 인스턴스와 형식입니다(그리드 대상). 없으면 nullptr 입니다. 원문을 다시 읽으면 주소가 바뀐다. */
        void*                  editSelectedPose();
        static const TypeInfo* getPoseType();
        /** @brief 그리드가 고른 포즈의 @p property 를 고쳤습니다 — 원문에 쓰고 알린다. */
        void commitPoseProperty( const PropertyInfo& property );
        /** @brief 고른 포즈를 복사해 뒤에 놓고(이름 `<이름>_copy`) 그것을 고릅니다. 새 포즈를 만드는 길이다. */
        void duplicateSelectedPose();
        /** @brief 고른 포즈를 뺄 수 있으면 true 입니다. 자기 목록(표정 · 비즘)의 마지막 하나는 빼지 않는다 — 새 포즈는 복사로 만들어 빈 목록에서는 만들 길이 없다. */
        [[nodiscard]] bool canRemoveSelectedPose() const;
        /** @brief 고른 포즈를 뺍니다(`canRemoveSelectedPose` 가 거짓이면 아무것도 하지 않는다). */
        void removeSelectedPose();
        /** @brief 고른 포즈의 @p targetIndex 번째 타깃 가중치를 정합니다(슬라이더). 끄는 동안의 편집은 놓을 때 되돌리기 한 단계다. */
        void setTargetWeight( uint32 targetIndex, float32 weight );

        // --- 미리보기 머리 -------------------------------------------------------------------------------------------
        // 미리보기 씬의 머리만 움직인다(문서가 아니라 되돌리기에 남지 않는다). 머리가 없으면 아무것도 하지 않는다.

        /** @brief 새 미리보기 씬에는 머리가 없다 — 놓은 머리와 걸어 둔 리그 · 포즈를 잊습니다. */
        void resetForNewScene();
        /** @brief 입력란이 직접 고치는 머리 프리팹 경로입니다(Spawn 을 눌러야 적용한다). */
        string& editBodyPrefabPath() { return _body.editInputPath(); }
        /** @brief 입력란의 머리 경로를 확정하고 다음 `syncPreview` 가 머리를 다시 놓게 합니다(Spawn 단추). */
        void commitBodyPrefabPath();
        /** @brief 슬라이더가 직접 고치는 포즈 미리보기 가중치(0 ~ 1)입니다. */
        float32& editPreviewWeight() { return _previewWeight; }
        /**
         * @brief 확정한 머리를 @p pScene 에 놓고(경로가 바뀌었을 때만), 편집 중인 리그와 지금 보일 것(고른 포즈 · 트랙의 한 시각)을 그 얼굴에 겁니다. 창이 그리기마다 부른다.
         * @details 머리에 `FacialAnimationComponent` 가 없으면 붙인다. 깜빡임 · 사카드는 끄고(값이 시간에 흔들리지 않게) 머리의 리그 경로는 비운다(리그는 이 문서의 것뿐이다). 바뀐 것만 다시 건다.
         */
        void syncPreview( Scene* pScene );
        /** @brief @p pScene 에 머리(스켈레탈 메시)가 있으면 true 입니다. */
        [[nodiscard]] bool hasBody( Scene* pScene ) const { return findBodyMesh( pScene ) != nullptr; }
        /**
         * @brief 미리보기 머리에서, 지금 보이는 포즈(고른 포즈, 트랙이면 그 시각에 가장 큰 무음 아닌 비즘의 포즈)의 첫 타깃의 모프 가중치입니다(지난 프레임 값).
         * @return 머리가 없거나 보이는 포즈에 타깃이 없거나 메시에 그 타깃이 없으면 false 입니다.
         */
        [[nodiscard]] bool tryGetPreviewMorphWeight( Scene* pScene, float32& outWeight ) const;

        // --- 비즘 트랙 -----------------------------------------------------------------------------------------------

        /** @brief 입력란이 직접 고치는 음성 에셋 경로입니다(`<…>/voice/<음성>.wav` — Load 를 눌러야 그 트랙을 읽는다). */
        string& editVoicePath() { return _voicePath; }
        /** @brief 입력란 음성의 비즘 트랙(임포트 산출물, `VisemeTrack::makePathForAudio`)을 읽어 시각 0 을 미리보기에 겁니다. 읽지 못하면 상태 줄에 까닭을 둔다. */
        void loadVoiceTrack();
        /** @brief 머리가 입력란의 음성을 런타임과 같은 길(`FacialAnimationComponent::speak`)로 말하게 합니다. 머리가 없으면 아무것도 하지 않습니다. */
        void speakVoice( Scene* pScene );
        /** @brief 트랙의 문지른 시각(초)을 정합니다(0 ~ 길이로 자른다). 트랙이 없으면 아무것도 하지 않습니다. */
        void     setTrackTime( float32 seconds );
        float32  getTrackTime() const { return _trackTime; }
        Duration getTrackDuration() const { return _track.getDuration(); }
        uint32   getTrackFrameCount() const { return _track.getFrameCount(); }
        /** @brief 문지른 시각에 가중치가 가장 큰 무음 아닌 비즘의 트랙 안 번호입니다(트랙의 첫 비즘이 무음이다). 모두 0 이면 0(무음)입니다. */
        uint32 getTrackViseme() const { return _trackViseme; }
        /** @brief 그 비즘의 이름입니다(표시용). 트랙이 없으면 빈 글입니다. */
        const utf8* getTrackVisemeName() const;

    private:
        expected<ReadResult, string> readDocument( string_view path, FacialDocument& outStaged, string& outStatus ) const override;
        void                         applyDocument( string_view path, FacialDocument&& staged, ReadResult result ) noexcept override;

        /** @brief 편집 중인 리그 인스턴스입니다. 사본이 열려 있지 않으면 nullptr 입니다. */
        [[nodiscard]] const FacialRig* findRig() const;
        /** @brief 원문이 바뀐 뒤 표를 다시 채우고 미리보기 머리에 리그를 다시 걸게 합니다. */
        void refreshAfterTextChange();
        /** @brief 고른 포즈의 타깃 줄을 다시 채웁니다. */
        void refreshTargetRows();
        /** @brief 머리가 바뀌었습니다(새 씬 · 다시 놓기) — 앞 얼굴에 걸어 둔 리그 · 표정 · 말하기 기록을 지워 다음 `syncPreview` 가 모두 다시 걸게 합니다. */
        void clearAppliedPreview();
        /** @brief @p pScene 에 놓은 머리의 스켈레탈 메시 · 얼굴입니다. 없으면 nullptr 입니다(이 호출 안에서만 씁니다). */
        [[nodiscard]] SkeletalMeshComponent*    findBodyMesh( Scene* pScene ) const;
        [[nodiscard]] FacialAnimationComponent* findFace( Scene* pScene ) const;
        /** @brief 원문이 바뀌었으면 그 글로 새 리그를 읽어 @p face 에 겁니다. 읽지 못하는 글(편집 도중의 겹친 이름)은 앞 리그를 그대로 둔다. */
        void applyRig( FacialAnimationComponent& face );
        /** @brief 지금 보일 표정 가중치와 붙들 비즘 자세를 @p face 에 겁니다(앞에 건 것과 같으면 건너뛴다). */
        void applyPreview( FacialAnimationComponent& face );
        /** @brief 지금 보이는 포즈입니다(고른 포즈, 트랙이면 그 시각의 무음 아닌 비즘의 포즈). 없으면 nullptr 입니다. */
        [[nodiscard]] const FacialPose* findShownPose() const;

    private:
        unique_ptr<ReflectedXMLDocument> _pDocument;          ///< 편집 사본(원문이 정본)
        DiskPath                         _loadedDiskPath;     ///< 읽은 리그의 디스크 경로
        vector<PoseRow>                  _listPoseRow;        ///< 표정 줄 다음에 비즘 줄
        vector<TargetRow>                _listTargetRow;      ///< 고른 포즈의 타깃
        EditorPreviewPrefabSlot          _body;               ///< 미리보기 머리 프리팹(입력란 · 확정 경로 · 놓은 머리)
        VisemeTrack                      _track;              ///< 읽은 비즘 트랙(없으면 비어 있다)
        string                           _voicePath;          ///< 음성 경로 입력란
        vector<float32>                  _listSampleWeight;   ///< 트랙을 문지른 시각의 비즘 가중치(트랙 비즘 순서, 재사용 버퍼)
        vector<hashed_string>            _listShownViseme;    ///< 이번에 붙들 비즘 이름(재사용 버퍼)
        vector<float32>                  _listShownWeight;    ///< 그 가중치
        vector<hashed_string>            _listHeldViseme;     ///< 얼굴에 붙들어 둔 비즘 이름(이번 것과 견준다)
        vector<float32>                  _listHeldWeight;     ///< 그 가중치
        hashed_string                    _appliedExpression;  ///< 얼굴에 가중치를 건 표정(없으면 빈 이름)
        ListSelection                    _selectedPose;       ///< 표에서 고른 포즈 줄
        uint64                           _rigVersion;         ///< 원문이 바뀔 때마다 오른다
        uint64                           _appliedRigVersion;  ///< 얼굴에 건 리그의 원문 판(다르면 다시 건다)
        float32                          _previewWeight;      ///< 포즈 미리보기 가중치
        float32                          _appliedWeight;      ///< 표정에 건 가중치
        float32                          _trackTime;          ///< 트랙의 문지른 시각(초)
        uint32                           _trackViseme;        ///< `getTrackViseme`
        FacialPreviewSource              _source;             ///< 지금 미리보기에 거는 것
        uint8                            _bFaceSpeaking  : 1; ///< 얼굴에 말하기(붙든 비즘 자세 · 음성)를 걸어 두었다 — 보일 비즘이 없어지면 멈춘다
        uint8                            _bPreviewForced : 1; ///< 다음 `applyPreview` 가 견주지 않고 다시 건다(새 머리 · 새 리그)
    };
} // namespace sw::editor

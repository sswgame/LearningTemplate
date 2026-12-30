/**
 * @file RetargetProfileEditModel.h
 * @brief 리타깃 프로파일 창의 문서 Model 입니다 — 편집 중인 프로필 한 벌과 그 편집 연산, 본 이름 글 · 새 항목 규칙. 연산이 성공하면 모델이 정한 되돌리기 이름으로 알린다(감사 E-16). ImGui 를 모릅니다.
 * @details 예전에는 창(View)이 프로필을 직접 고치고 이름을 붙여 알렸다. 이제 창은 읽기만 하고(`getProfile`), 고치는 길은 아래 연산뿐이다 — 언리얼 IK Retargeter 에디터가
 *          컨트롤러를 거쳐 에셋을 고치고 트랜잭션을 여는 자리와 같다. 문서를 통째로 바꾸는 읽기 · 되돌리기(`applyText`)는 편집이 아니라 알리지 않는다.
 *          창이 만드는 모든 중간 상태는 `RetargetProfile::toXML` 이 쓴 글을 `loadFromDetachedText` 이 다시 읽을 수 있어야 한다(되돌리기가 그 글로 돌아온다).
 *          본 목록이 빈 사슬과 겹친 사슬 이름은 다시 읽을 때 오류이므로 이름 규칙이 애초에 만들지 못하게 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"

#include "Engine/Animation/Retarget/RetargetProfile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @class RetargetProfileEditModel
     * @brief 편집 중인 리타깃 프로필 한 벌입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class RetargetProfileEditModel final : public EditorDocumentModel<RetargetProfile>
    {
    public:
        REFLECT_BODY( DevReflect );
        const RetargetProfile& getProfile() const { return _profile; }
        // 파일 읽기는 기반의 `loadDocument( path )` 다. 새 프로필에 읽어 다 읽었을 때만 바꾸므로, 읽지 못하면 열린 프로필이 그대로다.
        /** @brief 프로필을 펼친 한 벌의 글로 씁니다(문서 되돌리기의 글). */
        string captureText() const { return _profile.toXML(); }
        /** @brief 되돌리기 글로 프로필을 바꿉니다. 문서의 부모(`_base`)는 그대로입니다. 읽지 못하면 프로필을 그대로 두고 상태 줄에 알린 뒤 false 입니다. */
        [[nodiscard]] bool applyText( string_view text );
        /** @brief 읽기 · 되돌리기가 프로필을 통째로 바꾼 횟수입니다. 창은 이 값이 바뀌었으면 입력란과 미리보기를 다시 맞춘다. */
        uint32 getLoadCount() const { return _loadCount; }
        /** @brief 상태 줄에 @p status 를 보입니다(저장 결과 · 받지 않은 입력). 빈 글이면 지웁니다. */
        void setStatus( string_view status ) { _status = status; }

        /** @brief 두 스켈레톤 경로를 정하고 "Retarget skeletons" 로 알립니다. */
        void setSkeletonPaths( string_view sourcePath, string_view targetPath );
        /** @brief 루트 · 골반 짝을 정하고(이동 방법은 그대로) "Retarget root and pelvis" 로 알립니다. */
        void setRootAndPelvis( const hashed_string& sourceRoot, const hashed_string& targetRoot, const hashed_string& sourcePelvis, const hashed_string& targetPelvis );
        /** @brief 이동 방법을 정하고 "Retarget translation" 으로 알립니다. */
        void setTranslationMode( RetargetTranslationMode mode );
        /** @brief 같은 이름 자동 짝짓기를 정하고 "Retarget same names" 로 알립니다. */
        void setMapSameNames( bool bMap );
        /** @brief 이동 비율 덮어쓰기를 정하고 "Retarget height ratio" 로 알립니다. */
        void setHeightRatioOverride( float32 ratio );
        /** @brief 사슬 목록을 바꾸고 "Retarget chains" 로 알립니다. */
        void setChains( vector<RetargetChain>&& listChain );
        /** @brief 목표 자세를 바꾸고 "Retarget pose" 로 알립니다. */
        void setTargetPose( vector<RetargetPoseBone>&& listPose );
        /** @brief 본 짝 표를 바꾸고 "Retarget bone map" 으로 알립니다. */
        void setBonePairs( vector<RetargetBonePair>&& listPair );

        /** @brief "a, b" 를 이름 목록으로 읽습니다. */
        static vector<hashed_string> parseNames( string_view text );
        /** @brief 이름 목록을 "a, b" 로 잇습니다. */
        static string joinNames( const vector<hashed_string>& listName );
        /** @brief 이름과 두 본 목록 글로 새 사슬을 만듭니다. 이름을 쓸 수 없거나 한쪽 본 목록이 비면 비어 있습니다(빈 본 목록은 다시 읽을 때 오류입니다). */
        static optional<RetargetChain> makeChain( const vector<RetargetChain>& listChain, string_view name, string_view sourceText, string_view targetText );
        /** @brief 사슬 이름을 바꿉니다. 범위 밖이거나 쓸 수 없는 이름이면 false 이고 그대로입니다. */
        [[nodiscard]] static bool renameChain( vector<RetargetChain>& inoutListChain, size_t chainIndex, const hashed_string& name );
        /** @brief 목표 자세에 더할 수 있는 본이면 true 입니다. 이름이 비었거나 같은 본을 두 번 적으면 다시 읽을 때 오류입니다. */
        static bool canAddPoseBone( const vector<RetargetPoseBone>& listPose, const hashed_string& bone );
        /** @brief 본 이름 테이블에 더할 수 있는 짝이면 true 입니다. 이미 짝이 있는 대상 본을 또 적으면 앞 짝이 이기고 새 줄은 말없이 버려지므로 받지 않습니다. */
        static bool canAddBonePair( const vector<RetargetBonePair>& listPair, const hashed_string& source, const hashed_string& target );

    private:
        /**
         * @brief @p path 의 프로필을 새 값에 읽습니다. 없는 에셋은 새 프로필(`Missing`)이고, 읽지 못하면 `Invalid` 입니다.
         * @details 파일은 런타임과 같은 공유 캐시의 한 벌로 읽고 창은 그 사본을 고친다(저장하면 핫 리로드가 한 벌을 제자리에서 다시 읽는다).
         */
        expected<ReadResult, string> readDocument( string_view path, RetargetProfile& outStaged, string& outStatus ) const override;
        void                         applyDocument( string_view path, RetargetProfile&& staged, ReadResult result ) noexcept override;
        /** @brief 새 사슬 이름으로 쓸 수 있으면 true 입니다. 비었거나 겹친 이름은 다시 읽을 때 오류입니다. */
        FUNCTION( TestCallable )
        static bool canAddChain( const vector<RetargetChain>& listChain, const hashed_string& name );

    private:
        RetargetProfile _profile{};
        uint32          _loadCount{ 0 };
    };
} // namespace sw::editor

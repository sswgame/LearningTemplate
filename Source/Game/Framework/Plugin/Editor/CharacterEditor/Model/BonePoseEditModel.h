/**
 * @file BonePoseEditModel.h
 * @brief 스켈레톤(`.skeleton.xml`)을 읽어 본 목록 · 본 트리를 주고, 레퍼런스 포즈 덮어쓰기(`*.refpose.xml`)를 편집하는 모델입니다. ImGui 와 씬을 모릅니다.
 * @details 스켈레톤은 재임포트가 다시 쓰는 산출물이라 읽기만 한다. 편집은 `ReferencePoseOverride` 에만 쌓고 파일로 쓴다(적은 필드만 쓴다 — 위치만 고치면 회전 · 스케일은 임포트 값).
 *          본의 "지금 값"(`tryGetEffectiveTransform`)은 스켈레톤의 레퍼런스 포즈 위에 덮어쓰기를 얹은 결과이다. 좌우 짝은 이름 규칙(`MirrorNameRules`)으로 찾아 쌍으로 등록한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/Workspace/Undo/EditorDocumentState.h"

#include "Engine/Animation/Skeletal/Skeleton.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/MirrorNameRules.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/ReferencePoseOverride.h"

namespace sw
{
    class AssetID;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    /**
     * @class BonePoseEditModel
     * @brief 스켈레톤 하나(읽기 전용)와 레퍼런스 포즈 덮어쓰기 하나(편집 대상), 그 편집 기록입니다.
     */
    class BonePoseEditModel
    {
    public:
        using InteractionDelegate = EditorDocumentState<ReferencePoseOverride>::InteractionDelegate;

        /**
         * @brief 되돌리기를 @p stack(캐릭터 편집 창의 문서 스택)에 올립니다. 스택은 이 모델보다 오래 산다.
         * @param readInteraction 위젯 · 기즈모를 끄는 중인지 읽습니다. 끄는 동안의 편집은 한 단계다(`flushEdit` 가 놓은 뒤 올린다). 묶지 않으면 편집마다 한 단계다.
         */
        explicit BonePoseEditModel( CommandStack& stack, InteractionDelegate readInteraction = {} );

        // --- 스켈레톤 ------------------------------------------------------------------------------------------------

        /** @brief 스켈레톤을 정합니다(테스트와 이미 읽은 것을 넘길 때). 덮어쓰기는 그대로 둡니다. */
        void setSkeleton( const Skeleton& skeleton ) { _skeleton = skeleton; }
        /** @brief 에셋 경로(또는 절대 경로)의 스켈레톤을 읽습니다. 실패하면 현재 스켈레톤을 그대로 두고 false 입니다. */
        [[nodiscard]] bool loadSkeleton( const AssetID& assetID );
        const Skeleton&    getSkeleton() const { return _skeleton; }
        /** @brief 본 이름을 스켈레톤 순서로 모읍니다(`SocketEditModel::setBoneNames` 의 입력). */
        void collectBoneNames( vector<hashed_string>& outListBoneName ) const;
        /** @brief 본의 자식 인덱스를 스켈레톤 순서로 모읍니다. @p parentIndex 가 -1 이면 루트들입니다(본 트리를 그릴 때). */
        void collectChildren( int32 parentIndex, vector<uint32>& outListChild ) const;

        // --- 포즈 ----------------------------------------------------------------------------------------------------

        /** @brief 본의 지금 로컬 변환입니다 — 임포트 레퍼런스 위에 덮어쓰기를 얹은 값. 본이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetEffectiveTransform( const hashed_string& bone, BoneTransform& outTransform ) const;
        /** @brief 본에 덮어쓰기가 있으면 true 입니다. */
        bool                         hasOverride( const hashed_string& bone ) const { return _override.findOverride( bone ) != nullptr; }
        const ReferencePoseOverride& getOverride() const { return _override; }

        // --- 편집 ----------------------------------------------------------------------------------------------------
        // 값 편집은 바꿨으면 true, 지금 값과 같으면 false(기록 없음), 실패하면(없는 본) 아무것도 바꾸지 않고 기록도 남기지 않은 채 이유(`Error`)입니다.
        // 위젯 · 기즈모 끌기 한 번은 되돌리기 한 단계입니다(생성자의 읽기 함수가 정한다).

        [[nodiscard]] expected<bool> setTranslation( const hashed_string& bone, const float3& translation );
        /** @brief 회전을 도(`makeFromYawPitchRoll` 와 같은 배치)로 정합니다. */
        [[nodiscard]] expected<bool> setRotationDegrees( const hashed_string& bone, const float3& degrees );
        [[nodiscard]] expected<bool> setScale( const hashed_string& bone, const float3& scale );
        /** @brief 본의 덮어쓰기를 지웁니다(임포트 값으로). 덮어쓰기가 없으면 오류입니다. */
        [[nodiscard]] expected<void> clearBone( const hashed_string& bone );
        /**
         * @brief 본의 덮어쓰기를 반대편 본에 뒤집어 적습니다. 반대편 이름은 @p rules 로 찾고, 스켈레톤에 있어야 합니다. 짝을 쌍으로 등록합니다.
         * @return 반대편 본 이름입니다.
         */
        [[nodiscard]] expected<hashed_string> mirrorBone( const hashed_string& bone, const MirrorNameRules& rules );
        void                                  setMirrorAxis( CoordinateAxis axis ) { _override.setMirrorAxis( axis ); }
        /** @brief 쥔 끄는 구간이 있고 위젯 · 기즈모를 놓았으면 한 단계로 올립니다. 창이 그리기마다 부른다. */
        void flushEdit() { _state.flush(); }

        // --- 읽기 · 쓰기 · 되돌리기 ----------------------------------------------------------------------------------

        /** @brief XML 에서 읽어 덮어쓰기를 바꿉니다. 실패하면 그대로 두고 false 입니다. 성공하면 기록을 지우고 "저장된 상태" 로 맞춥니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );
        [[nodiscard]] bool loadFromFile( const DiskPath& absolutePath );
        /** @brief 덮어쓰기를 비웁니다. 기록을 지우고 "저장된 상태" 로 맞춥니다. */
        void   clear();
        string saveToString() const { return _override.saveToString(); }
        /** @brief 파일에 씁니다. 성공하면 "저장된 상태" 로 맞춥니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, const DiskPath& path );
        /** @brief 이 파일의 편집 단계가 저장 지점과 다르면 true 입니다(`EditorDocumentState::isUnsaved` — 창 스택의 다른 파일 편집과 가른다). */
        bool isUnsaved() const { return _state.isUnsaved(); }
        /** @brief 편집을 버리고 마지막으로 읽거나 저장한 상태로 돌아갑니다(창의 "Don't Save"). 기록을 지웁니다. 그 글을 다시 읽지 못하면 그대로 두고 false 입니다. */
        [[nodiscard]] bool revertToSaved() { return loadFromDetachedText( string( _state.getSaved() ), "(saved reference pose state)" ); }
        // 되돌리기는 창 스택의 undo · redo 하나다(Ctrl+Z · History 창 · 단추). 모델에 두면 창 스택 맨 위(다른 파일의 편집일 수 있다)를 되돌린다.

    private:
        /** @brief 본의 지금 값을 구합니다. 스켈레톤에 없으면 오류입니다. */
        [[nodiscard]] expected<BoneTransform> findCurrent( const hashed_string& bone ) const;
        /** @brief 덮어쓰기 @p edit 를 편집 창구로 넣습니다(@p label 은 되돌리기 이름). */
        void commitOverride( string_view label, const BoneOverride& edit );

    private:
        using CaptureDelegate = EditorDocumentState<ReferencePoseOverride>::CaptureDelegate;
        using ApplyDelegate   = EditorDocumentState<ReferencePoseOverride>::ApplyDelegate;
        using MeasureDelegate = EditorDocumentState<ReferencePoseOverride>::MeasureDelegate;

    private:
        Skeleton                                   _skeleton;
        ReferencePoseOverride                      _override;
        EditorDocumentState<ReferencePoseOverride> _state; ///< 저장한 글 · 되돌리기
    };
} // namespace sw::editor

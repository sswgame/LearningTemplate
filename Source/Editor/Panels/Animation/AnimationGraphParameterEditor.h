/**
 * @file AnimationGraphParameterEditor.h
 * @brief 애니메이션 그래프 패널의 파라미터 탭(그래프 에셋의 "parameters")과, 파라미터 이름 칸이 쓰는 고르기 상자입니다.
 * @details 유니티 Animator 창의 Parameters 탭 · 언리얼 AnimBP 변수 목록 자리다. 조건 · 가중치 · 분기 칸은 글을 적지 않고 이 목록에서 종류가 맞는 것만 고른다.
 *          그래서 로드의 선언 대조(`AnimationGraphAsset::validateParameterUses`)에서 오류가 날 이름을 에디터가 쓰지 않는다. 편집 명령은 `AnimationGraphEditModel` 에 있다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/Widgets/Model/EditorTextFieldDraft.h"

namespace sw
{
    enum class AnimationParameterKind : uint8;

    class AnimationGraphAsset;
} // namespace sw

namespace sw::editor
{
    class DocumentEditRecorder;

    /** @brief 파라미터 탭입니다. 패널이 하나 들고 그래프를 빌려 그립니다. */
    class AnimationGraphParameterEditor
    {
    public:
        /**
         * @brief 파라미터 목록(이름 · 종류 · 기본값 · 쓰임)과 더하기 · 지우기를 그립니다. 편집은 @p recorder 로 알린다.
         * @return 이번 프레임에 고쳤으면 true 입니다(패널은 이름이 바뀌었을 수 있는 초안을 버린다).
         */
        bool draw( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder );

        /**
         * @brief 파라미터 이름 칸입니다. 선언 가운데 종류가 @p kind 나 @p otherKind 인 것만 보이고, @p bAllowNone 이면 맨 앞에 "(none)" 이 있습니다.
         * @details 상자는 @p pMark, 항목은 `<pMark>.<이름>` · `<pMark>.none` 으로 시나리오 표지를 남긴다. 선언에 없는 이름이 들어 있으면(손으로 고친 파일) 미리보기에 그렇게 보인다.
         * @return 고른 이름이 바뀌었으면 true 입니다.
         */
        static bool drawPicker( const utf8* pID, const utf8* pMark, const AnimationGraphAsset& graph, hashed_string& inoutName, AnimationParameterKind kind, AnimationParameterKind otherKind,
                                bool bAllowNone );

    private:
        EditorTextFieldDraft                 _nameDraft; ///< 파라미터 이름 칸의 초안
        unordered_map<hashed_string, uint32> _useCount;  ///< 이름마다 쓰는 칸 수(프레임마다 한 번 훑어 채운다 — 줄마다 그래프를 다시 훑지 않는다)
    };
} // namespace sw::editor

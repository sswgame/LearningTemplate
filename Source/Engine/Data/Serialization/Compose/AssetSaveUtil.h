/**
 * @file AssetSaveUtil.h
 * @brief 글 에셋을 되쓰는 한 길입니다 — 있던 파일의 조건(`_when`)을 지키고, 부모(`_base`)와의 차이로 쓰고, 덮어쓰기 층의 값이 원본에 박히지 않게 막습니다.
 * @details 읽기(`AssetComposer`)는 부모 · 조건 · 층을 모두 펼친 글을 준다. 그 사본을 그대로 쓰면 펼친 값이 파일에 박히므로, 저장은 펼치기의 반대로 되돌린 글을 쓴다.
 *          디스크 쓰기와 새 파일의 GUID 는 `AssetIOPolicy::writeAssetText` 가 맡는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Delegate.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 차이 글을 다시 읽어 펼친 글을 돌려줍니다. 읽지 못하면 빈 글입니다(`AssetSaveUtil::saveDelta`). */
    using AssetRereadFunction = Delegate<string( const string& deltaText )>;

    class AssetTagSet;

    struct DataInheritanceSchema;

    /**
     * @struct AssetSaveUtil
     * @brief 에셋 저장의 입구입니다(전부 static). 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    struct SW_API AssetSaveUtil
    {
        REFLECT_BODY( DevReflect );
        /**
         * @class SaveText
         * @brief 저장 입구(`AssetSaveUtil::saveText`)에 넘기는 글 한 벌입니다 — 쓸 글과, 그 글이 칸을 뺐으면(형식 기본값 · 부모와 같은 칸) 같은 내용을 칸을 빼지 않고 쓴 글.
         * @details 빠진 칸은 "그대로" 인지 "기본값으로 되돌림" 인지 글만으로 가릴 수 없다 — 조건(`_when`)이 정한 칸을 되돌릴 때 빼지 않은 글에서 편집한 값을 읽는다.
         *          언리얼이 CDO 차이 저장과 별도로 플랫폼별 값을 편집 값과 함께 드는 것과 같은 몫이다. 글은 가리키기만 한다 — 부르는 쪽이 저장이 끝날 때까지 쥔다.
         */
        class SW_API SaveText
        {
        public:
            /** @brief 칸을 빼지 않은 글입니다(쓰는 쪽이 모든 칸을 쓴다). */
            [[nodiscard]] static SaveText makeComplete( string_view text ) { return SaveText( text, text ); }
            /** @brief 기본값 · 부모와 같은 칸을 뺀 글 @p text 와, 같은 내용을 칸을 빼지 않고 쓴 글 @p completeText 입니다(차이 저장은 펼친 글). */
            [[nodiscard]] static SaveText makeWithComplete( string_view text, string_view completeText ) { return SaveText( text, completeText ); }

            string_view getText() const { return _text; }
            /** @brief 칸을 빼지 않은 글입니다(뺀 칸이 없으면 `getText` 와 같다). */
            string_view getCompleteText() const { return _completeText; }

        private:
            SaveText( string_view text, string_view completeText )
                : _text{ text }
                , _completeText{ completeText }
            {
            }

        private:
            string_view _text;
            string_view _completeText;
        };

        /**
         * @brief 글 에셋을 디스크에 씁니다(폴더가 없으면 만듭니다). 저장 입구(직렬화기 · 형식의 `saveToFile`)가 모두 이 함수를 지납니다 — 있던 파일의 조건을 지키고(`restoreConditions`), 덮어쓰기 층을 얹어 읽은 에셋은 층 값이 원본에 박히므로 쓰지 않습니다.
         * @param pTagOverride 사본을 바꿔 끼운 태그로 읽었으면 그 축입니다(`AssetComposer::withTagOverride`) — 조건을 되돌릴 때 읽은 태그와 같아야 편집이 맞는 조건에 들어간다. nullptr 이면 엔진 태그입니다.
         * @return 쓰지 못하면 false 입니다(까닭은 로그).
         */
        [[nodiscard]] static bool saveText( const AbsolutePath& absPath, const SaveText& text, const AssetTagSet* pTagOverride = nullptr );

        /**
         * @brief 부모와의 차이 글 @p deltaText 를 다시 읽어 펼친 글 @p fullText 와 같은지 봅니다. @p reread 가 비었으면 보지 않습니다.
         * @details 칸을 형식 기본값으로 되돌린 편집은 차이로 적을 수 없다. 그때 부모 없는 한 벌로 쓰면 변형이 끊기므로 쓰지 않고 알린다(언리얼 Blueprint 의 CDO 차이 저장, Godot 씬 상속의 프로퍼티 복원과 같은 자리 — 기억에 의존).
         * @return 다르면 그 까닭입니다(로그는 부르는 쪽이 남깁니다).
         */
        [[nodiscard]] static expected<void> validateDeltaReadsBack( const string& deltaText, string_view fullText, string_view baseID, const AssetRereadFunction& reread );
        /** @brief 차이를 만들어(`DataInheritance::tryMakeDelta`) 다시 읽어 봅니다(`validateDeltaReadsBack`). 편집 창처럼 까닭을 화면에 적는 쪽이 부릅니다. */
        [[nodiscard]] static expected<void> makeCheckedDelta( string_view fullText, string_view parentFullText, const DataInheritanceSchema& schema, string_view baseID, const AssetRereadFunction& reread, string& outDeltaText );
        /**
         * @brief `_base` 문서 저장의 한 벌입니다. 부모와의 차이를 만들고, 다시 읽어 대조하고, 씁니다. 실패는 오류 로그(`AssetSave.DeltaNotSaved` · `AssetSave.WriteFailed`)를 남기고 false 입니다.
         * @param reread 다시 읽어 펼친 글을 돌려주는 함수입니다(읽지 못하면 빈 글). 비면 대조하지 않습니다.
         */
        [[nodiscard]] static bool saveDelta( const AbsolutePath& absPath, string_view fullText, string_view parentFullText, const DataInheritanceSchema& schema, string_view baseID, const AssetRereadFunction& reread = nullptr );

    private:
        /**
         * @brief 저장할 글 @p savedText 에 원본 @p sourceText 의 조건을 되돌립니다. 편집기 사본은 지금 태그로 푼 값을 들어(형식의 칸에 조건이 들 자리가 없다) 그대로 쓰면 `_when` 이 사라지고 푼 값이 파일에 박힌다.
         * @details 언리얼이 플랫폼별 값을 편집 값과 따로 두는 것과 같은 결과를 글 수준에서 얻는다(기억에 의존). 규칙(열쇠 · 스키마)을 쓰지 않는다 — 읽기의 조건 단계와 같은 까닭이다.
         *          - 참인 조건이 정한 칸: 값이 그대로면 원본의 값을 되돌리고, 바뀌었으면 편집이 그 조건의 값이다(같은 태그로 다시 읽으면 편집한 값이다. 다른 태그의 값은 건드리지 않는다).
         *            저장할 글이 그 칸을 뺐으면(기본값 · 부모와 같다) 칸을 빼지 않은 글 @p completeText 의 값이 편집한 값이다 — 기본값으로 되돌린 편집도 조건에 든다.
         *          - 그 밖의 칸: 저장할 글이 맞다. 거짓인 조건은 그대로 남는다.
         *          - 참인 조건이 뺀 원소: 사본에 없으니 원본에서 되돌린다.
         *          - 원소 짝: 같은 이름 안에서 같은 값의 속성이 가장 많은 것이다. 짝이 없는 조건 든 원소는 목록 원소면 지운 것으로 보고, 차이 저장(`_base`)이나 구조체 칸이면 남긴다(부모 · 기본값과 같아 저장이 뺀 것일 수 있다).
         * @return 원본의 조건이 틀렸거나 두 글의 루트가 다르면 오류를 남기고 false 입니다(저장하지 않는다). 원본에 조건이 없으면 @p savedText 그대로입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool restoreConditions( const SaveText& savedText, string_view sourceText, string_view id, const AssetTagSet& tags, string& outText );
    };
} // namespace sw

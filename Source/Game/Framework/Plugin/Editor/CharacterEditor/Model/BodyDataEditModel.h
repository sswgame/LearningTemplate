/**
 * @file BodyDataEditModel.h
 * @brief 몸 데이터 파일 하나(`*.bodyshape.xml` 채널 매핑 · `*.bodyprofiles.xml` 지글 · 주름 · 체액 경로 · `*.itemvisuals.xml` 구간 별칭)를 원소 열쇠 경로로 고치는 편집 모델입니다(되돌리기 · 저장).
 * @details 편집 대상은 파일 글이다 — 원소를 열쇠(`이름[속성=값]`)의 경로로 짚어 속성을 바꾸고, 없는 원소는 그 열쇠로 만든다(파생 프로필의 지글 묶음을 처음 고치면 그 프로필에
 *          덮어쓰기 원소가 생긴다. 상속 표가 열쇠로 합친다). 글 전체가 되돌리기 한 단계의 값이다(`EditorDocumentState<string>`). 몸 데이터 파일은 작다.
 *          주석을 남긴 채 읽어(`XMLDocument::parseKeepingComments`) 저장해도 파일의 설명이 사라지지 않는다. 저장하면 외형 데이터 감시가 다시 읽어 미리보기 몸에 걸린다.
 *          언리얼은 데이터 에셋의 디테일 패널 편집이 트랜잭션 버퍼에 남는 자리다 — 여기서는 데이터가 XML 이라 글이 정본이다. ImGui 와 씬을 모릅니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Workspace/Undo/EditorDocumentState.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    class AssetWriter;

    /** @brief 원소 경로의 한 칸입니다 — 이름과(있으면) 가르는 속성 · 값. 속성이 비면 그 이름의 첫 자식입니다. */
    struct BodyDataElementKey
    {
        string _element{};
        string _keyAttribute{};
        string _keyValue{};
    };

    /** @brief 한 번에 바꾸는 속성 하나입니다(`setAttributes`). */
    struct BodyDataAttribute
    {
        const utf8* _pName{ nullptr };
        string      _value{};
    };

    /** @class BodyDataEditModel @brief 파일 머리말 참고. */
    REFLECT( DevReflect )
    class BodyDataEditModel
    {
    public:
        REFLECT_BODY( DevReflect );
        using InteractionDelegate = EditorDocumentState<string>::InteractionDelegate;

        /**
         * @brief 되돌리기를 @p stack(캐릭터 편집 창의 문서 스택)에 올립니다. 스택은 이 모델보다 오래 산다.
         * @param readInteraction 위젯을 끄는 중인지 읽습니다. 끄는 동안의 편집은 한 단계다(`flushEdit` 가 놓은 뒤 올린다). 묶지 않으면 편집마다 한 단계다.
         */
        explicit BodyDataEditModel( CommandStack& stack, InteractionDelegate readInteraction = {} );

        /** @brief 디스크 파일 @p diskPath 를 엽니다. 같은 파일이 이미 열려 있고 고치지 않았으면 다시 읽지 않습니다. */
        [[nodiscard]] bool openFile( const DiskPath& diskPath );
        /** @brief 지금 글을 연 파일에 씁니다. 성공하면 "저장된 상태" 로 맞춥니다. */
        [[nodiscard]] bool save( AssetWriter& writer );
        /** @brief 편집을 버리고 마지막으로 읽거나 저장한 글로 돌아갑니다(창의 "Don't Save"). 고친 것이 없으면 그대로입니다. 그 글을 다시 읽지 못하면 false 입니다. */
        [[nodiscard]] bool revertToSaved();
        void               close();

        bool            isOpen() const { return _doc.getRoot().isValid(); }
        bool            isUnsaved() const { return _state.isUnsaved(); } ///< 이 파일의 편집 단계로 본다(창 스택의 다른 파일 편집과 가른다)
        const DiskPath& getDiskPath() const { return _diskPath; }
        const string&   getError() const { return _error; }
        /** @brief 마지막으로 문서를 글로 굳히는 데 든 시간(마이크로초)입니다. 글 전체를 다시 쓰므로 감시 값(`Editor.CharacterEditorBodyDataSerializeMicros`)으로 본다. */
        uint32 getLastSerializeMicros() const { return _lastSerializeMicros; }

        /** @brief 경로의 원소가 있으면 true 입니다. */
        bool hasElement( vector_reference<const BodyDataElementKey> path ) const;
        /** @brief 경로 원소의 속성 글입니다. 원소 · 속성이 없으면 빈 글입니다. */
        string readAttribute( vector_reference<const BodyDataElementKey> path, const utf8* pAttribute ) const;
        /** @brief 경로 원소의 속성을 @p value 로 바꿉니다(없는 원소는 열쇠 속성을 단 채 만든다). 이미 같은 값이면 false 이고 기록하지 않습니다. 끄는 동안의 편집은 한 단계입니다. */
        bool setAttribute( vector_reference<const BodyDataElementKey> path, const utf8* pAttribute, string_view value );
        /** @brief 경로 원소의 속성 여럿을 한 되돌리기 단계로 바꿉니다(없는 원소는 만든다 — 새 축 · 새 덮어쓰기). 바뀐 것이 없으면 false 입니다. */
        bool setAttributes( vector_reference<const BodyDataElementKey> path, vector_reference<const BodyDataAttribute> listAttribute );
        /** @brief 경로 원소를 만듭니다(열쇠 속성만 단다). 이미 있으면 false 입니다. 되돌리기 한 단계입니다. */
        bool ensureElement( vector_reference<const BodyDataElementKey> path );
        /** @brief 쥔 끄는 구간이 있고 위젯을 놓았으면 한 단계로 올립니다. 창이 그리기마다 부른다. */
        void flushEdit() { _state.flush(); }
        // 되돌리기는 창 스택의 undo · redo 하나다(Ctrl+Z · History 창 · 단추). 모델에 두면 창 스택 맨 위(다른 파일의 편집일 수 있다)를 되돌린다.

    private:
        /** @brief 경로 원소입니다. @p bCreate 면 없는 칸을 만들며 걷는다(문서를 고친다 — 부르는 쪽이 기록한다). */
        XMLNode findElement( vector_reference<const BodyDataElementKey> path, bool bCreate ) const;
        /** @brief 편집 창구로 @p mutate(문서 원소를 고친다)를 부르고 글을 낡음으로 둡니다. 부르는 쪽이 바뀔 것을 먼저 가렸다. */
        template <typename TMutate>
        void commitEdit( string_view label, TMutate&& mutate );
        /** @brief 글 @p text 로 문서를 다시 읽습니다(되돌리기 · 다시 하기). */
        [[nodiscard]] bool reparse( const string& text );
        /** @brief 글 @p text 를 문서로 엽니다(기록을 비우고 "저장된 상태" 로 맞춘다). 읽지 못하면 false 이고 이유는 `getError` 입니다. @p diskPath 는 저장할 곳(비면 저장하지 않는다). */
        [[nodiscard]] FUNCTION( TestCallable )
        bool openText( string_view text, const DiskPath& diskPath );
        /**
         * @brief 글이 낡았으면 문서를 글로 굳히고 지금 문서의 글을 돌려줍니다. 스냅숏 · 저장도 이것을 부른다.
         * @details 끄는 구간(슬라이더)은 프레임마다 고치지만 글은 단계를 올릴 때 한 번만 있으면 된다. 편집마다 굳히면 끄는 동안 프레임마다 파일 전체를 쓴다.
         */
        FUNCTION( TestCallable )
        const string& syncText();

    private:
        using CaptureDelegate = EditorDocumentState<string>::CaptureDelegate;
        using ApplyDelegate   = EditorDocumentState<string>::ApplyDelegate;

    private:
        XMLDocument                 _doc;
        string                      _text;
        DiskPath                    _diskPath;
        string                      _error;
        EditorDocumentState<string> _state;
        uint32                      _lastSerializeMicros; ///< `getLastSerializeMicros`
        uint8                       _bTextStale : 1;      ///< 문서를 고친 뒤 `_text` 를 아직 굳히지 않았다
        [[maybe_unused]] uint8      _reserved   : 7;
    };
} // namespace sw::editor

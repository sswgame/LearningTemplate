/**
 * @file EditorMetadataGenerator.h
 * @brief 개발 전용 단위에 드는 에디터 메타데이터(표시 · 편집 필드, 슬라이더 범위) 줄 표의 생성기입니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"

namespace sw
{
    struct ParsedHeader;
    struct ParserSession;
    struct ParsedTypeInfo;

    /** @brief 입력 하나의 에디터 메타데이터를 냅니다. 받은 참조와 글은 부르는 쪽(`CodeGenerator`)이 갖고 있습니다. */
    class EditorMetadataGenerator
    {
    public:
        EditorMetadataGenerator( const ParsedHeader& header, string_view sourceFilePath, const ParserSession& session );

        /** @brief 머리 · 줄 표 · 정적 등록을 출력합니다. `.gen.meta.cpp` 와 inl 이 함께 쓴다. */
        void emitEditorMetadata( CodeEmitBuffer& buffer ) const;

    private:
        /** @brief 타입 하나의 에디터 메타데이터 줄(`EditorMetadataRowTable::Row`)들을 모읍니다. 적은 것이 없으면 비어 있습니다. */
        void collectTypeEditorRows( const ParsedTypeInfo& typeInfo, vector<string>& outListRow ) const;

    private:
        const ParsedHeader&  _header;
        string_view          _sourceFilePath;
        const ParserSession& _session;
    };
} // namespace sw

/**
 * @file XMLElementPath.h
 * @brief 데이터 표가 적는 원소 경로(`Class/Learn` — 루트의 자식부터 '/' 로 잇는다)를 나누고 문서에서 따라가는 함수입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

namespace sw
{
    /** @struct XMLElementPath @brief 원소 경로 글의 규칙입니다. */
    struct XMLElementPath
    {
        /** @brief 원소 경로 글 @p path(`A/B/C`)를 원소 이름 목록으로 나눕니다. 빈 칸은 버린다. */
        static vector<string> split( string_view path ) { return StringUtil::splitToStrings( path, "/", StringUtil::kSplitTrimDropEmpty ); }

        /** @brief @p node 아래에서 경로 @p listPath 의 @p depth 번째 원소부터 따라가 끝 원소마다 @p visitor 를 부릅니다. */
        template <typename TVisitor>
        static void visit( const XMLNode& node, const vector<string>& listPath, size_t depth, const TVisitor& visitor )
        {
            for ( const XMLNode child : node.children( listPath[depth].c_str() ) )
            {
                if ( depth + 1 == listPath.size() )
                    visitor( child );
                else
                    visit( child, listPath, depth + 1, visitor );
            }
        }
    };
} // namespace sw

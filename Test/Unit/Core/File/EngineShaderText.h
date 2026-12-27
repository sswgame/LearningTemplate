/**
 * @file EngineShaderText.h
 * @brief 엔진 셰이더 원문(`Content/engine/resource/shaders/<파일>`)을 읽는 테스트 도우미입니다(Tests 폴더라 배포에 없다).
 * @details C++ 상수와 셰이더 짝이 같은 값 · 이름을 쓰는지 글로 견주는 케이스가 쓴다. 프로젝트 루트가 없거나 읽지 못하면 빈 글이라 케이스의 찾기가 진다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include <tuple>

namespace sw::test
{
    struct EngineShaderText
    {
        static string read( const utf8* pFileName )
        {
            const AbsolutePath projectRoot = ProcessRoots::get()._project;
            string             text;
            if ( projectRoot.empty() == false )
                std::ignore = FileUtil::readTextFile( projectRoot.join( "Content/engine/resource/shaders" ).join( pFileName ), text ).has_value();
            return text;
        }

        /** @brief @p text 에서 @p name 뒤의 값(공백 다음 첫 토큰 — `#define 이름 값` · `이름 = 값u;`)을 읽습니다. 정렬 공백은 포매터가 바꾸므로 토큰만 본다. */
        static string findTokenAfter( const string& text, const string& name )
        {
            const size_t namePosition = text.find( name );
            if ( namePosition == string::npos )
                return string{};
            size_t     cursor      = namePosition + name.size();
            const auto isSeparator = []( utf8 character )
            { return character == ' ' || character == '='; };
            const auto isValueChar = []( utf8 character )
            { return character > ' ' && character != ';'; };
            while ( cursor < text.size() && isSeparator( text[cursor] ) )
            {
                ++cursor;
            }
            size_t end = cursor;
            while ( end < text.size() && isValueChar( text[end] ) ) // 공백 · 줄 끝(제어 문자)에서 멈춘다
            {
                ++end;
            }
            return text.substr( cursor, end - cursor );
        }
    };
} // namespace sw::test

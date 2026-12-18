/**
 * @file EngineShaderText.h
 * @brief 엔진 셰이더 원문(`Content/engine/shaders/<파일>`)을 읽는 테스트 도우미입니다(Tests 폴더라 배포에 없다).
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
                std::ignore = FileUtil::readTextFile( projectRoot.join( "Content/engine/shaders" ).join( pFileName ), text ).has_value();
            return text;
        }
    };
} // namespace sw::test

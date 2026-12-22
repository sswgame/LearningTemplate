#pragma once

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/World/Scene/SceneDocument.h"

namespace sw::test
{
    /** @brief 스트리밍 · 세이브 테스트가 문서에 바로 넣는 씬 오브젝트 줄(`SceneObjectNode`)입니다. 씬 컴포넌트 하나를 든 오브젝트 글을 싣는다. */
    struct SceneTestNode
    {
        /**
         * @brief 파일 id @p fileID · 이름 @p name 인 오브젝트 줄을 짓습니다. 씬 컴포넌트는 로컬 자리 @p position 이다.
         * @param sceneAttributes 씬 컴포넌트에 더 얹을 칸(예: `_localID="1"` · 붙이기 칸)
         * @param extraComponents 씬 컴포넌트 뒤에 놓을 컴포넌트 글(예: 내비 표면)
         */
        static SceneDocument::SceneObjectNode make( uint64 fileID, string_view name, string_view position, string_view sceneAttributes = {}, string_view extraComponents = {} )
        {
            SceneDocument::SceneObjectNode node{};
            node._fileID = fileID;
            node._name   = string( name );
            StringBuilder<constant::buffer::kMax512> xml;
            xml.appendFormat( "<GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"true\"><_listComponent><SceneComponent _localPosition=\"%#\" %#/>%#</_listComponent></GameObject>", name,
                              position, sceneAttributes, extraComponents );
            node._embeddedXML = string( xml.view() );
            return node;
        }
    };
} // namespace sw::test

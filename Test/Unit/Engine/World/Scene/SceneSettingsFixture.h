/**
 * @file SceneSettingsFixture.h
 * @brief 테스트가 씬 XML 글을 짓는 도우미입니다. 씬 읽기가 요구하는 `<SceneSettings>` 의 필수 칸을 이 헤더 한 곳에서 채웁니다.
 * @details 필수 칸이 바뀌면 이 헤더만 고친다. 테스트마다 설정 글을 베껴 두면 베낀 곳마다 읽기가 거절돼 테스트가 진다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/String/StringBuilder.h"

#include <initializer_list>

namespace sw::test
{
    /** @brief 테스트 씬의 `<SceneSettings>` 값입니다. 기본값은 스트리밍을 끈 최소 설정(격자 없음)입니다. */
    struct SceneSettingsFixture
    {
        bool        _bStreaming{ false };
        uint32      _maxCellLoadsPerFrame{ 0 };
        uint32      _addToWorldBudgetMicroseconds{ 0 };
        uint32      _cellSize{ 0 };
        uint32      _loadingRadius{ 0 };
        string_view _extraAttributes{}; ///< `<SceneSettings>` 에 더 얹을 칸(예: `_hlodMergeMaxInstanceCount="2"`)
        string_view _extraChildren{};   ///< `<_cellGrid>` 다음에 놓을 자식 글(예: 데이터 레이어)
    };

    /** @brief 테스트 씬의 XML 글을 짓습니다. */
    struct SceneXMLTestUtil
    {
        /** @brief @p settings 로 `<SceneSettings>` 글을 짓습니다. */
        static string makeSceneSettingsXML( const SceneSettingsFixture& settings = {} )
        {
            StringBuilder<constant::buffer::kMax512> builder;
            builder.appendFormat( "<SceneSettings _bStreaming=\"%#\" _unloadMargin=\"0\" _maxCellLoadsPerFrame=\"%#\" _addToWorldBudgetMicroseconds=\"%#\" ", settings._bStreaming ? "true" : "false",
                                  settings._maxCellLoadsPerFrame, settings._addToWorldBudgetMicroseconds );
            builder.append( settings._extraAttributes );
            builder.appendFormat( "><_cellGrid _cellSize=\"%#\" _loadingRadius=\"%#\" />", settings._cellSize, settings._loadingRadius );
            builder.append( settings._extraChildren );
            builder.append( "</SceneSettings>" );
            return string( builder.view() );
        }

        /**
         * @brief 씬 글을 짓습니다. 루트 `<Scene>` 에 `<SceneSettings>` 를 넣고 @p body 를 잇습니다.
         * @param body `<SceneSettings>` 뒤에 올 글(보통 `<gameObjectElements>…</gameObjectElements>`)
         * @param rootExtraAttributes 루트에 더 얹을 칸
         */
        static string makeMinimalSceneXML( string_view name, string_view body, const SceneSettingsFixture& settings = {}, string_view rootExtraAttributes = {} )
        {
            StringBuilder<constant::buffer::kMax512> builder;
            builder.appendFormat( "<Scene formatVersion=\"0\" name=\"%#\" %#>%#", name, rootExtraAttributes, makeSceneSettingsXML( settings ) );
            builder.append( body );
            builder.append( "</Scene>" );
            return string( builder.view() );
        }

        /** @brief 씬 오브젝트 글 @p listGameObject 를 차례로 `<gameObjects>` 에 담은 씬 글을 짓습니다(`SceneXMLTestUtil::makeMinimalSceneXML` 과 같은 설정 · 루트 칸). */
        static string makeGameObjectsXML( string_view name, std::initializer_list<string_view> listGameObject, const SceneSettingsFixture& settings = {},
                                          string_view rootExtraAttributes = {} )
        {
            StringBuilder<constant::buffer::kMax4096> builder;
            builder.append( "<gameObjects>" );
            for ( const string_view gameObjectNode : listGameObject )
            {
                builder.append( gameObjectNode );
            }
            builder.append( "</gameObjects>" );
            return makeMinimalSceneXML( name, builder.view(), settings, rootExtraAttributes );
        }
    };

} // namespace sw::test

/**
 * @file MapCheckPanelTestAccess.h
 * @brief 테스트가 `MapCheckPanel` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Panels/Level/MapCheck/MapCheckPanel.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "MapCheckPanelTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct MapCheckPanelTestAccess @brief `MapCheckPanel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MapCheckPanelTestAccess
    {
        static constexpr const utf8* kViewStateField = "_viewState";

        static bool selectRowObject( const MapCheckPanel& self, uint32 rowIndex )
        {
            return rowIndex < test::ReflectedFieldRead::readReference<MapCheckViewState>( self, kViewStateField )._listRow.size() && MapCheckViewModel::selectObject( test::ReflectedFieldRead::readReference<MapCheckViewState>( self, kViewStateField )._listRow[rowIndex]._issue._sourceID );
        }
        static uint32 getRowCount( const MapCheckPanel& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<MapCheckViewState>( self, kViewStateField )._listRow.size() ); }
    };
} // namespace sw::editor

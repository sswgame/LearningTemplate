/**
 * @file HierarchyPanelTestAccess.h
 * @brief 테스트가 `HierarchyPanel` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Editor/Panels/Level/Scene/HierarchyPanel.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "HierarchyPanelTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @brief 화면 밖 행 건너뛰기를 칸으로 껐다 켭니다(`PROPERTY( Transient )` 개발 구성 칸). 위치가 같은지 본다. */
    struct HierarchyPanelTestAccess
    {
        static constexpr const utf8* kFilterBufferField = "_filterBuffer";
        static constexpr const utf8* kDrawnRootCountField = "_drawnRootCount";
        static constexpr const utf8* kLastDrawnRootIDField = "_lastDrawnRootID";

        static constexpr const utf8* kSkipOffscreenRowsField = "_bSkipOffscreenRows";

        static void        setOffscreenRowSkip( HierarchyPanel& panel, bool bEnabled ) { test::ReflectedFieldRead::write<bool>( panel, kSkipOffscreenRowsField, bEnabled ); }
        static void        setFilterText( HierarchyPanel& self, string_view filterText ) { test::ReflectedFieldRead::edit<fixed_string<constant::buffer::kMax128>>( self, kFilterBufferField ) = filterText; }
        static string_view getFilterText( const HierarchyPanel& self ) { return test::ReflectedFieldRead::readReference<fixed_string<constant::buffer::kMax128>>( self, kFilterBufferField ).view(); }
        static uint32      getDrawnRootCount( const HierarchyPanel& self ) { return test::ReflectedFieldRead::read<uint32>( self, kDrawnRootCountField ); }
        static uint64      getLastDrawnRootID( const HierarchyPanel& self ) { return test::ReflectedFieldRead::read<uint64>( self, kLastDrawnRootIDField ); }
    };
} // namespace sw::editor

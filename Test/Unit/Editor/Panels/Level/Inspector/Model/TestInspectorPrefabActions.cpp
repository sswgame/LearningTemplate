#include "pch.h"

#include "Core/Container/string.h"

#include "Editor/Panels/Level/Inspector/Model/InspectorViewModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestInspectorPrefabActions )

using namespace sw;
using namespace sw::editor;

/** @brief [InspectorPrefabActionsTest] 프리팹 단추마다 툴팁 키가 따로다(바깥 프리팹 적용 단추가 일반 적용의 설명을 보였다) */
SW_TEST_CASE( InspectorPrefabActionsTest, EachActionHasItsOwnTooltip )
{
    constexpr uint32 kCount = static_cast<uint32>( InspectorPrefabAction::Count );
    for ( uint32 first = 0; first < kCount; ++first )
    {
        const string_view firstKey{ InspectorViewModel::getPrefabActionTooltipKey( static_cast<InspectorPrefabAction>( first ) ) };
        SW_EXPECT_FALSE( firstKey.empty() );
        for ( uint32 second = first + 1; second < kCount; ++second )
        {
            SW_EXPECT_TRUE( firstKey != string_view{ InspectorViewModel::getPrefabActionTooltipKey( static_cast<InspectorPrefabAction>( second ) ) } );
        }
    }
    SW_EXPECT_TRUE( string_view{ InspectorViewModel::getPrefabActionTooltipKey( InspectorPrefabAction::ApplyToOuter ) } == "EditorInspector.ApplyToOuterPrefab" );
}

SW_TEST_FILE_END()

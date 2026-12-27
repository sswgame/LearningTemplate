#include "pch.h"

#include "Editor/Automation/Model/EditorTestSelection.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Tools/Client/Automation/Runner/TestRunOutputParser.h"

#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Shell/Widgets/Model/EditorListFilter.h"

#include "Engine/Data/Content/AssetPaths.h"

namespace sw::editor
{
    namespace
    {
        struct EditorTestSelectionInternal
        {
            /** @brief 패턴에 이름 하나를 잇습니다. 자체 테스트 패턴과 `--test-filter` 가 모두 쉼표로 가른다. */
            static void appendToPattern( string& inoutPattern, const string& name )
            {
                if ( inoutPattern.empty() == false )
                    inoutPattern += ',';
                inoutPattern += name;
            }
        };
    } // namespace

    void EditorTestSelection::setCases( vector<string> cases )
    {
        _cases = std::move( cases );
        rebuildVisible();
    }

    void EditorTestSelection::setFilter( string_view filter )
    {
        if ( filter == string_view( _filter ) )
            return;
        _filter = string( filter );
        rebuildVisible();
    }

    void EditorTestSelection::setSelected( string_view name, bool bSelected )
    {
        const auto selectedIt = ContainerUtil::find( _selectedSet, name );
        if ( bSelected && selectedIt == _selectedSet.end() )
            _selectedSet.insert( string( name ) );
        else if ( bSelected == false && selectedIt != _selectedSet.end() )
            _selectedSet.erase( selectedIt );
        rebuildSelectedPattern();
    }

    string_view EditorTestSelection::findLeafName( string_view name )
    {
        const string_view suite = TestRunOutputParser::findSuiteName( name );
        return name.size() > suite.size() + 1 ? name.substr( suite.size() + 1 ) : name;
    }

    void EditorTestSelection::rebuildVisible()
    {
        _groupList.clear();
        _visiblePattern.clear();
        const EditorListFilter filter{ string_view( _filter ) };
        for ( uint32 index = 0; index < static_cast<uint32>( _cases.size() ); ++index )
        {
            const string& name = _cases[index];
            if ( filter.matches( name ) == false )
                continue;
            EditorTestSelectionInternal::appendToPattern( _visiblePattern, name );

            // 뒤에서부터 찾는다 — 스위트는 대개 붙어 있어 바로 맞는다.
            const string_view suite  = TestRunOutputParser::findSuiteName( name );
            size_t            group  = _groupList.size();
            bool              bFound = false;
            while ( group > 0 && bFound == false )
            {
                --group;
                bFound = string_view( _groupList[group]._name ) == suite;
            }
            if ( bFound == false )
            {
                group = _groupList.size();
                _groupList.push_back( EditorTestGroup{ string( suite ), {} } );
            }
            _groupList[group]._caseIndices.push_back( index );
        }
        rebuildSelectedPattern();
    }

    void EditorTestSelection::rebuildSelectedPattern()
    {
        _selectedPattern.clear();
        for ( const EditorTestGroup& group : _groupList )
        {
            for ( const uint32 index : group._caseIndices )
            {
                if ( isSelected( _cases[index] ) )
                    EditorTestSelectionInternal::appendToPattern( _selectedPattern, _cases[index] );
            }
        }
    }

    void EditorScenarioList::setFromFiles( const vector<AbsolutePath>& filePaths, const AbsolutePath& root )
    {
        _paths.clear();
        for ( const AbsolutePath& filePath : filePaths )
        {
            string     assetID   = AssetPaths::toContentAssetID( root, filePath.str() ); // 뿌리 밖 파일은 빈 글이다
            const bool bScenario = StringUtil::endsWith( assetID, AutomationScenario::kExtension ) && EditorContentScan::isAutomationAsset( assetID );
            if ( bScenario )
                _paths.push_back( std::move( assetID ) );
        }
        VectorUtil::sort( _paths );
        if ( VectorUtil::contains( _paths, _chosen ) == false )
            _chosen.clear();
    }
} // namespace sw::editor

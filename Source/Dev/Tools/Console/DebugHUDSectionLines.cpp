#include "pch.h"

#include "Dev/Tools/Console/DebugHUDSectionLines.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DebugHUDBudgetPolicy.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionWriter.inl"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    void DebugHUDSectionLines::write( const DebugHUDSectionRegistration& section, DebugHUDSectionWriter& writer )
    {
        const uint32 firstLine = writer.getLineCount();
        if ( section._pFunc != nullptr )
            section._pFunc( writer );
        writeWatches( section, writer );
        const DebugHUDRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<DebugHUDRegistrySubsystem>();
        if ( pRegistry == nullptr )
            return;
        for ( uint32 index = firstLine; index < writer.getLineCount(); ++index )
        {
            const DebugHUDSectionWriter::Line& line = writer.getLineAt( index );
            if ( pRegistry->isOverBudget( section._pName, line._label, line._value ) )
                writer.markWarning( index );
        }
    }

    namespace
    {
        struct DebugHUDSectionLinesInternal
        {
            static void writeWatch( const AutomationWatchRegistration& watch, const AutomationWatchQuery& query, DebugHUDSectionWriter& writer )
            {
                AutomationWatchValue value;
                if ( AutomationWatchRegistry::read( watch, query, value ) == false )
                    writer.addLine( watch._pName, "-" ); // 지금 낼 값이 없다(씬이 없음 등)
                else if ( value._bText )
                    writer.addLine( watch._pName, value.getText() ); // 열거자 이름
                else
                    writer.addLineFormat( watch._pName, "%.2f", value._number );
            }

            /** @brief 명령 @p pCommand 의 섹션 인자를 등록부에서 찾습니다. 등록부 · 섹션이 없으면 실패입니다. */
            [[nodiscard]] static expected<const DebugHUDSectionRegistration*, DevCommandFailure> findSection( const utf8* pCommand, const string& name )
            {
                const DebugHUDRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<DebugHUDRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return DevCommandFailure::makeFormat( "%#: no debug HUD registry", pCommand );
                const DebugHUDSectionRegistration* const pSection = pRegistry->findSection( name );
                if ( pSection == nullptr )
                    return DevCommandFailure::makeFormat( "%#: no section '%#' (hud list)", pCommand, name );
                return pSection;
            }

            /**
             * @brief `hud.print <섹션>` — 섹션 줄을 한 번 지어 줄마다 로그(`DebugHUDSubsystem.PrintLine`)와 답으로 낸다. HUD 를 켜지 않고 Output Log · 시나리오가 읽는다.
             * @details 본문은 HUD 가 부를 때와 같다(읽기만 한다). 게임 스레드에서 돈다(개발 명령은 게임 스레드에서 실행된다).
             */
            static DevCommandResult runPrint( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                const expected<const DebugHUDSectionRegistration*, DevCommandFailure> section = findSection( "hud.print", listArgument[0] );
                if ( section.has_value() == false )
                    return DevCommandFailure::make( section.error() );
                const DebugHUDSectionRegistration* const pSection = *section;
                const string_view                        filter   = listArgument.size() > 1 ? string_view( listArgument[1] ) : string_view{};
                DebugHUDSectionWriter                    writer{ key };
                writer.showAllLines();
                DebugHUDSectionLines::write( *pSection, writer );
                DevCommandReply reply = DevCommandReply::ok();
                reply.appendFormat( "[%#]", pSection->_pTitle );
                for ( uint32 index = 0; index < writer.getLineCount(); ++index )
                {
                    const DebugHUDSectionWriter::Line& line = writer.getLineAt( index );
                    if ( DebugHUDSectionLines::matchesFilter( line._label, filter ) == false )
                        continue;
                    const utf8* const pMark = line._style == DebugHUDLineStyle::Warning ? " (warning)" : "";
                    SW_LOG_INFO_ID( "DebugHUDSubsystem.PrintLine", "[%#] %#: %#%#", pSection->_pName, line._label, line._value, pMark );
                    reply.appendFormat( "\n  %#: %#%#", line._label, line._value, pMark );
                }
                return reply;
            }

            /** @brief `hud.sort <섹션> <label|value> <asc|desc> [거르기]` — 개발 창과 같은 정렬 · 거르기 결과를 로그로 냅니다. */
            static DevCommandResult runSort( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                const expected<const DebugHUDSectionRegistration*, DevCommandFailure> section = findSection( "hud.sort", listArgument[0] );
                if ( section.has_value() == false )
                    return DevCommandFailure::make( section.error() );
                const DebugHUDSectionRegistration* const pSection   = *section;
                const bool                               bByLabel   = listArgument[1] == "label";
                const bool                               bAscending = listArgument[2] == "asc";
                const bool                               bBadSort   = bByLabel == false && listArgument[1] != "value";
                const bool                               bBadOrder  = bAscending == false && listArgument[2] != "desc";
                if ( bBadSort || bBadOrder )
                    return DevCommandFailure::invalidArguments();

                const string_view     filter = listArgument.size() > 3 ? string_view( listArgument[3] ) : string_view{};
                DebugHUDSectionWriter writer{ key };
                writer.showAllLines();
                DebugHUDSectionLines::write( *pSection, writer );
                const DebugHUDRowSort                   sort    = bByLabel ? DebugHUDRowSort::Label : DebugHUDRowSort::Value;
                const vector<DebugHUDSectionLines::Row> listRow = DebugHUDSectionLines::makeRows( writer, filter, sort, bAscending ? SortOrder::Ascending : SortOrder::Descending );
                DevCommandReply                         reply   = DevCommandReply::ok();
                for ( uint32 index = 0; index < static_cast<uint32>( listRow.size() ); ++index )
                {
                    const DebugHUDSectionLines::Row& row = listRow[index];
                    SW_LOG_INFO_ID( "DebugStats.Row", "[%#] row %# %#: %#", pSection->_pName, index, row._label, row._value );
                    reply.appendFormat( "\n  %#: %#", row._label, row._value );
                }
                return reply;
            }

            /** @brief `hud.csv <섹션> <파일> [거르기]` — 섹션 줄을 CSV 로 `DebugStats/` 아래에 씁니다. */
            static DevCommandResult runCSV( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                const expected<const DebugHUDSectionRegistration*, DevCommandFailure> section = findSection( "hud.csv", listArgument[0] );
                if ( section.has_value() == false )
                    return DevCommandFailure::make( section.error() );
                const DebugHUDSectionRegistration* const pSection = *section;
                const string_view                        filter   = listArgument.size() > 2 ? string_view( listArgument[2] ) : string_view{};
                DebugHUDSectionWriter                    writer{ key };
                writer.showAllLines();
                DebugHUDSectionLines::write( *pSection, writer );
                const CSVTable         table = DebugHUDSectionLines::makeTable( pSection->_pName, writer, filter );
                const expected<string> path  = DebugHUDSectionLines::writeCSVFile( pSection->_pName, table, listArgument[1] );
                if ( path.has_value() == false )
                    return DevCommandFailure::make( path.error() );
                return DevCommandReply::okFormat( "%# rows -> %#", table._listRow.size(), *path );
            }

            /** @brief `hud.budget <섹션> <줄> <상한>` · `hud.budget clear` · `hud.budget reset`(데이터 예산). */
            static DevCommandResult runBudget( const vector<string>& listArgument )
            {
                DebugHUDRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<DebugHUDRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return DevCommandFailure::make( "hud.budget: no debug HUD registry" );
                if ( listArgument.size() == 1 && listArgument[0] == "clear" )
                {
                    pRegistry->clearBudgets();
                    return DevCommandReply::ok( "hud.budget: cleared" );
                }
                if ( listArgument.size() == 1 && listArgument[0] == "reset" )
                {
                    if ( DebugHUDSectionLines::applyDataBudgets( *pRegistry ) == false )
                        return DevCommandFailure::make( "hud.budget: the data budgets could not be read (see the log)" );
                    return DevCommandReply::ok( "hud.budget: reset to the data budgets" );
                }
                float32 maxValue{ 0.0f };
                if ( listArgument.size() != 3 || StringUtil::parseFloat( listArgument[2], maxValue ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<const DebugHUDSectionRegistration*, DevCommandFailure> section = findSection( "hud.budget", listArgument[0] );
                if ( section.has_value() == false )
                    return DevCommandFailure::make( section.error() );
                pRegistry->setBudget( ( *section )->_pName, listArgument[1], maxValue );
                return DevCommandReply::okFormat( "hud.budget: %# %# <= %#", listArgument[0], listArgument[1], maxValue );
            }
        };
    } // namespace

    void DebugHUDSectionLines::writeWatches( const DebugHUDSectionRegistration& section, DebugHUDSectionWriter& writer )
    {
        if ( section._pWatchGroup == nullptr )
            return;
        vector<const AutomationWatchRegistration*> listWatch;
        AutomationWatchRegistry::collectSceneWatches( section._pWatchGroup, listWatch );
        const AutomationWatchQuery query = AutomationWatchQuery::make( engine::ActiveSceneUtil::findActiveObjectManager(), {}, {} );
        for ( const AutomationWatchRegistration* pWatch : listWatch )
        {
            DebugHUDSectionLinesInternal::writeWatch( *pWatch, query, writer );
        }
    }

    void DebugHUDSectionLines::writeObjectWatches( const GameObjectManager& manager, const GameObject& object, DebugHUDSectionWriter& writer )
    {
        vector<const AutomationWatchRegistration*> listWatch;
        AutomationWatchRegistry::collectObjectWatches( object, listWatch );
        const AutomationWatchQuery query = AutomationWatchQuery::makeForObject( manager, object );
        for ( const AutomationWatchRegistration* pWatch : listWatch )
        {
            DebugHUDSectionLinesInternal::writeWatch( *pWatch, query, writer );
        }
    }

    SW_DEV_SCENE_COMMAND( DebugHUDPrint, "hud.print", "hud.print <section> [filter]", "Run one debug HUD section once and print its lines to the log (no HUD needed; Output Log and scenarios read it)",
                          &DebugHUDSectionLinesInternal::runPrint );
    SW_DEV_SCENE_COMMAND( DebugHUDSort, "hud.sort", "hud.sort <section> <label|value> <asc|desc> [filter]", "Print one debug HUD section sorted and filtered like the Debug Stats window",
                          &DebugHUDSectionLinesInternal::runSort );
    SW_DEV_SCENE_COMMAND( DebugHUDCSV, "hud.csv", "hud.csv <section> <file> [filter]", "Write one debug HUD section to a CSV file under DebugStats/", &DebugHUDSectionLinesInternal::runCSV );
    SW_DEV_COMMAND( DebugHUDBudget, "hud.budget", "hud.budget <section|clear|reset> [line] [max]", "Warn when a HUD line value exceeds a limit", &DebugHUDSectionLinesInternal::runBudget );

    void DebugHUDSectionLines::applyBudgets( DebugHUDRegistrySubsystem& registry, const DebugHUDBudgetPolicy& policy )
    {
        for ( const DebugHUDBudgetEntry& entry : policy._listBudget )
        {
            registry.setBudget( entry._section, entry._label, entry._maxValue );
        }
    }

    bool DebugHUDSectionLines::applyDataBudgets( DebugHUDRegistrySubsystem& registry )
    {
        const expected<DebugHUDBudgetPolicy> policy = ConfigSubsystem::readConfig( DebugHUDBudgetPolicy::kConfigFile );
        if ( policy.has_value() == false )
        {
            SW_LOG_ERROR_ID( "DebugStats.BudgetPolicyInvalid", "%#", policy.error() );
            return false;
        }
        registry.clearBudgets();
        applyBudgets( registry, *policy );
        SW_LOG_INFO_ID( "DebugStats.BudgetsApplied", "debug stats budgets applied: count=%#", policy->_listBudget.size() );
        return true;
    }

    bool DebugHUDSectionLines::matchesFilter( string_view label, string_view filter )
    {
        return filter.empty() || StringUtil::contains( label, filter, TextCase::IgnoreCase );
    }

    bool DebugHUDSectionLines::isPlainFileName( string_view fileName )
    {
        const bool bHasSeparator = fileName.find_first_of( "/\\:" ) != string_view::npos;
        return fileName.empty() == false && fileName[0] != '.' && bHasSeparator == false;
    }

    vector<DebugHUDSectionLines::Row> DebugHUDSectionLines::makeRows( const DebugHUDSectionWriter& writer, string_view filter, DebugHUDRowSort sort, SortOrder order )
    {
        vector<Row> listRow;
        for ( uint32 index = 0; index < writer.getLineCount(); ++index )
        {
            const DebugHUDSectionWriter::Line& line = writer.getLineAt( index );
            if ( matchesFilter( line._label, filter ) == false )
                continue;
            const uint8 bWarning = line._style == DebugHUDLineStyle::Warning ? SW_TRUE : SW_FALSE;
            listRow.push_back( { line._label, line._value, line._object, index, bWarning } );
        }
        if ( sort == DebugHUDRowSort::None )
            return listRow;
        const bool bAscending = order == SortOrder::Ascending;
        VectorUtil::sort( listRow, [sort, bAscending]( const Row& lhs, const Row& rhs )
        {
            if ( sort == DebugHUDRowSort::Label )
            {
                const int32 compared = StringUtil::compare( lhs._label, rhs._label, TextCase::IgnoreCase );
                if ( compared != 0 )
                    return bAscending ? compared < 0 : compared > 0;
                return lhs._sourceIndex < rhs._sourceIndex;
            }
            const optional<float32> lhsNumber = DebugHUDRegistrySubsystem::parseValueNumber( lhs._value );
            const optional<float32> rhsNumber = DebugHUDRegistrySubsystem::parseValueNumber( rhs._value );
            if ( lhsNumber.has_value() != rhsNumber.has_value() )
                return lhsNumber.has_value();
            if ( lhsNumber.has_value() && *lhsNumber != *rhsNumber )
                return bAscending ? *lhsNumber < *rhsNumber : *lhsNumber > *rhsNumber;
            return lhs._sourceIndex < rhs._sourceIndex;
        } );
        return listRow;
    }

    GameObjectHandle DebugHUDSectionLines::findLineObject( const DebugHUDSectionWriter& writer, string_view label )
    {
        for ( uint32 index = 0; index < writer.getLineCount(); ++index )
        {
            const DebugHUDSectionWriter::Line& line = writer.getLineAt( index );
            if ( line._object.isValid() && StringUtil::equals( line._label, label, TextCase::IgnoreCase ) )
                return line._object;
        }
        return GameObjectHandle{};
    }

    expected<string> DebugHUDSectionLines::writeCSVFile( string_view sectionName, const CSVTable& table, string_view fileName )
    {
        if ( isPlainFileName( fileName ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "not a plain file name", string( fileName ) } );
        const ProcessRoots&  roots  = ProcessRoots::get();
        const AbsolutePath   folder = ( roots._bRunFromParent == 1 ? roots._run : roots._output ).join( constant::path::kOutputFolders._pDebugStats );
        const expected<void> ready  = FileUtil::ensureFolderExists( folder );
        if ( ready.has_value() == false )
            return unexpected( ready.error() );
        const AbsolutePath path = folder.join( fileName );
        if ( table.writeFile( path ) == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "could not write the CSV file", string( path.str() ) } );
        SW_LOG_INFO_ID( "DebugStats.CSVWritten", "debug stats: [%#] rows=%# %#", sectionName, table._listRow.size(), path.str() );
        return string( path.str() );
    }

    CSVTable DebugHUDSectionLines::makeTable( string_view sectionName, const DebugHUDSectionWriter& writer, string_view filter )
    {
        CSVTable table{};
        table._listHeader = { "Section", "Line", "Value", "Warning" };
        for ( uint32 index = 0; index < writer.getLineCount(); ++index )
        {
            const DebugHUDSectionWriter::Line& line = writer.getLineAt( index );
            if ( matchesFilter( line._label, filter ) == false )
                continue;
            table._listRow.push_back( { string( sectionName ), line._label, line._value, line._style == DebugHUDLineStyle::Warning ? "1" : "0" } );
        }
        return table;
    }
} // namespace sw

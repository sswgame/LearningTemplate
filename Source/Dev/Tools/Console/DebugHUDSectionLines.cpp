#include "pch.h"

#include "Dev/Tools/Console/DebugHUDSectionLines.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionFormat.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    void DebugHUDSectionLines::write( const DebugHUDSectionRegistration& section, DebugHUDSectionWriter& writer )
    {
        const uint32 firstLine = writer.getLineCount();
        if ( section._pFunc != nullptr )
            section._pFunc( writer );
        writeWatches( section, writer );
        const DebugHUDRegistrySubsystem* const pRegistry = engine::findSubsystem<DebugHUDRegistrySubsystem>();
        if ( pRegistry == nullptr )
            return;
        for ( uint32 index = firstLine; index < writer.getLineCount(); ++index )
        {
            const DebugHUDLine& line = writer.getLineAt( index );
            if ( pRegistry->isOverBudget( section._pName, line._label, line._value ) )
                writer.markWarning( index );
        }
    }

    void DebugHUDSectionLines::writeWatches( const DebugHUDSectionRegistration& section, DebugHUDSectionWriter& writer )
    {
        if ( section._pWatchGroup == nullptr )
            return;
        vector<const AutomationWatchRegistration*> listWatch;
        AutomationWatchRegistry::collectSceneWatches( section._pWatchGroup, listWatch );
        const AutomationWatchQuery query = AutomationWatchQuery::make( engine::findActiveObjectManager(), {}, {} );
        for ( const AutomationWatchRegistration* pWatch : listWatch )
        {
            AutomationWatchValue value;
            if ( AutomationWatchRegistry::read( *pWatch, query, value ) == false )
                writer.addLine( pWatch->_pName, "-" ); // 지금 낼 값이 없다(씬이 없음 등)
            else if ( value._bText )
                writer.addLine( pWatch->_pName, value._text ); // 열거자 이름
            else
                writer.addLineFormat( pWatch->_pName, "%.2f", value._number );
        }
    }

    namespace
    {
        struct DebugHUDSectionLinesInternal
        {
            /**
             * @brief `hud.print <섹션>` — 섹션 줄을 한 번 지어 줄마다 로그(`DebugHUDSubsystem.PrintLine`)와 답으로 낸다. HUD 를 켜지 않고 Output Log · 시나리오가 읽는다.
             * @details 본문은 HUD 가 부를 때와 같다(읽기만 한다). 게임 스레드에서 돈다(개발 명령은 게임 스레드에서 실행된다).
             */
            static DevCommandResult runPrint( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                const DebugHUDRegistrySubsystem* const pRegistry = engine::findSubsystem<DebugHUDRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return DevCommandFailure::make( "hud.print: no debug HUD registry" );
                const DebugHUDSectionRegistration* const pSection = pRegistry->findSection( listArgument[0] );
                if ( pSection == nullptr )
                    return DevCommandFailure::makeFormat( "hud.print: no section '%#' (hud list)", listArgument[0] );
                const string_view     filter = listArgument.size() > 1 ? string_view( listArgument[1] ) : string_view{};
                DebugHUDSectionWriter writer{ key };
                DebugHUDSectionLines::write( *pSection, writer );
                DevCommandReply reply = DevCommandReply::ok();
                reply.appendFormat( "[%#]", pSection->_pTitle );
                for ( uint32 index = 0; index < writer.getLineCount(); ++index )
                {
                    const DebugHUDLine& line = writer.getLineAt( index );
                    if ( DebugHUDSectionLines::matchesFilter( line._label, filter ) == false )
                        continue;
                    const utf8* const pMark = line._style == DebugHUDLineStyle::Warning ? " (warning)" : "";
                    SW_LOG_INFO_ID( "DebugHUDSubsystem.PrintLine", "[%#] %#: %#%#", pSection->_pName, line._label, line._value, pMark );
                    reply.appendFormat( "\n  %#: %#%#", line._label, line._value, pMark );
                }
                return reply;
            }

            /** @brief `hud.csv <섹션> <파일> [거르기]` — 섹션 줄을 CSV 로 `DebugStats/` 아래에 씁니다. */
            static DevCommandResult runCSV( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                const DebugHUDRegistrySubsystem* const pRegistry = engine::findSubsystem<DebugHUDRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return DevCommandFailure::make( "hud.csv: no debug HUD registry" );
                const DebugHUDSectionRegistration* const pSection = pRegistry->findSection( listArgument[0] );
                if ( pSection == nullptr )
                    return DevCommandFailure::makeFormat( "hud.csv: no section '%#' (hud list)", listArgument[0] );
                const string& fileName = listArgument[1];
                if ( DebugHUDSectionLines::isPlainFileName( fileName ) == false )
                    return DevCommandFailure::makeFormat( "hud.csv: '%#' is not a plain file name", fileName );

                const string_view     filter = listArgument.size() > 2 ? string_view( listArgument[2] ) : string_view{};
                DebugHUDSectionWriter writer{ key };
                DebugHUDSectionLines::write( *pSection, writer );
                const CSVTable table = DebugHUDSectionLines::makeTable( pSection->_pName, writer, filter );

                const ProcessRoots&  roots  = ProcessRoots::get();
                const AbsolutePath   folder = ( roots._bRunFromParent == 1 ? roots._run : roots._saved ).join( "DebugStats" );
                const expected<void> ready  = FileUtil::ensureFolderExists( folder );
                if ( ready.has_value() == false )
                    return DevCommandFailure::make( ready.error() );
                const AbsolutePath path = folder.join( fileName );
                if ( table.writeFile( path ) == false )
                    return DevCommandFailure::makeFormat( "hud.csv: could not write %#", path.str() );
                SW_LOG_INFO_ID( "DebugStats.CSVWritten", "debug stats: [%#] rows=%# %#", pSection->_pName, table._listRow.size(), path.str() );
                return DevCommandReply::okFormat( "%# rows -> %#", table._listRow.size(), path.str() );
            }

            /** @brief `hud.budget <섹션> <줄> <상한>` · `hud.budget clear`. */
            static DevCommandResult runBudget( const vector<string>& listArgument )
            {
                DebugHUDRegistrySubsystem* const pRegistry = engine::findSubsystem<DebugHUDRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return DevCommandFailure::make( "hud.budget: no debug HUD registry" );
                if ( listArgument.size() == 1 && listArgument[0] == "clear" )
                {
                    pRegistry->clearBudgets();
                    return DevCommandReply::ok( "hud.budget: cleared" );
                }
                float32 maxValue{ 0.0f };
                if ( listArgument.size() != 3 || StringUtil::parseFloat( listArgument[2], maxValue ) == false )
                    return DevCommandFailure::invalidArguments();
                const DebugHUDSectionRegistration* const pSection = pRegistry->findSection( listArgument[0] );
                if ( pSection == nullptr )
                    return DevCommandFailure::makeFormat( "hud.budget: no section '%#' (hud list)", listArgument[0] );
                pRegistry->setBudget( pSection->_pName, listArgument[1], maxValue );
                return DevCommandReply::okFormat( "hud.budget: %# %# <= %#", listArgument[0], listArgument[1], maxValue );
            }
        };
    } // namespace

    SW_DEV_SCENE_COMMAND( DebugHUDPrint, "hud.print", "hud.print <section> [filter]", "Run one debug HUD section once and print its lines to the log (no HUD needed; Output Log and scenarios read it)",
                          &DebugHUDSectionLinesInternal::runPrint );
    SW_DEV_SCENE_COMMAND( DebugHUDCSV, "hud.csv", "hud.csv <section> <file> [filter]", "Write one debug HUD section to a CSV file under DebugStats/", &DebugHUDSectionLinesInternal::runCSV );
    SW_DEV_COMMAND( DebugHUDBudget, "hud.budget", "hud.budget <section|clear> [line] [max]", "Warn when a HUD line value exceeds a limit", &DebugHUDSectionLinesInternal::runBudget );

    bool DebugHUDSectionLines::matchesFilter( string_view label, string_view filter )
    {
        return filter.empty() || StringUtil::contains( label, filter, TextCase::IgnoreCase );
    }

    bool DebugHUDSectionLines::isPlainFileName( string_view fileName )
    {
        const bool bHasSeparator = fileName.find_first_of( "/\\:" ) != string_view::npos;
        return fileName.empty() == false && fileName[0] != '.' && bHasSeparator == false;
    }

    CSVTable DebugHUDSectionLines::makeTable( string_view sectionName, const DebugHUDSectionWriter& writer, string_view filter )
    {
        CSVTable table{};
        table._listHeader = { "Section", "Line", "Value", "Warning" };
        for ( uint32 index = 0; index < writer.getLineCount(); ++index )
        {
            const DebugHUDLine& line = writer.getLineAt( index );
            if ( matchesFilter( line._label, filter ) == false )
                continue;
            table._listRow.push_back( { string( sectionName ), line._label, line._value, line._style == DebugHUDLineStyle::Warning ? "1" : "0" } );
        }
        return table;
    }
} // namespace sw

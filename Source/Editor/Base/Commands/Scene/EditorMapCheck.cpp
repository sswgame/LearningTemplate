#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorMapCheck.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/World/Object/GameObject/Serialization/SceneValidationIssuesSubsystem.h"

#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"

namespace sw::editor
{
    namespace
    {
        struct EditorMapCheckInternal
        {
            /** @brief 검사 출처 번호의 표시 비트입니다(오브젝트 id 는 이 비트를 쓰지 않는다). */
            static constexpr uint64 kCheckSourceBit = 1ull << 63u;

            /** @brief 검사할 팩입니다: 활성 게임이 싣는 팩과, 그 의존 줄에 없지만 늘 함께 실리는 엔진 팩. 활성 게임이 없으면 비어 있습니다. */
            static vector<string> collectCheckedPackRoots()
            {
                vector<string> listPackRoot = EditorPaths::collectGamePackRoots();
                if ( listPackRoot.empty() == false )
                    VectorUtil::addUnique( listPackRoot, string_view{ constant::path::kEnginePack } );
                return listPackRoot;
            }
        };
    } // namespace

    SW_DEFINE_REGISTRY( EditorMapCheckRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName );

    EditorMapCheckRegistration::Report::Report( const vector<string>& listPackAsset )
        : _pListPackAsset{ &listPackAsset }
        , _listIssue{}
    {
    }

    void EditorMapCheckRegistration::Report::add( LogLevel severity, string_view label, string_view message )
    {
        ValidationIssue& issue = _listIssue.emplace_back();
        issue._severity        = severity;
        issue._sourceLabel     = string( label );
        issue._message         = string( message );
    }

    uint64 EditorMapCheck::makeSourceID( string_view registrationID )
    {
        return Hash::compute( registrationID, TextCase::Exact ) | EditorMapCheckInternal::kCheckSourceBit;
    }

    bool EditorMapCheck::isCheckSource( uint64 sourceID )
    {
        return ( sourceID & EditorMapCheckInternal::kCheckSourceBit ) != 0;
    }

    vector<string> EditorMapCheck::collectPackAssets( const vector<string>& listPackRoot )
    {
        const AssetPaths& assetPaths = editor::EditorSubsystem::getSubsystem<AssetPaths>();
        vector<string>    listAsset;
        vector<DiskPath>  listFile;
        for ( const string& packRoot : listPackRoot )
        {
            const DiskPath packFolder = EditorPaths::findContentFolder( packRoot );
            if ( packFolder.empty() )
                continue;
            listFile.clear();
            (void)EditorContentScan::collectFiles( packFolder, ".xml", listFile, ScanDepth::Recursive );
            for ( const DiskPath& file : listFile )
            {
                string     assetID  = assetPaths.toAssetID( file );
                const bool bChecked = assetID.empty() == false && EditorContentScan::isAutomationAsset( assetID ) == false;
                if ( bChecked )
                    listAsset.push_back( std::move( assetID ) );
            }
        }
        return listAsset;
    }

    uint32 EditorMapCheck::runAll( GameObjectManager& manager )
    {
        using MapCheckRegistry = NamedEntryRegistry<EditorMapCheckRegistration>;
        const Stopwatch                 stopwatch;
        const vector<string>            listPackAsset = collectPackAssets( EditorMapCheckInternal::collectCheckedPackRoots() );
        SceneValidationIssuesSubsystem& log           = manager.getSubsystem<SceneValidationIssuesSubsystem>();
        uint32                          count         = 0;
        for ( uint32 index = 0; index < MapCheckRegistry::getCount(); ++index )
        {
            const EditorMapCheckRegistration&  registration = MapCheckRegistry::getAt( index );
            EditorMapCheckRegistration::Report report{ listPackAsset };
            registration._pfnCheck( manager, report );
            log.replaceIssues( makeSourceID( registration._pID ), report.getIssues() );
            count += static_cast<uint32>( report.getIssues().size() );
        }
        SW_LOG_INFO_ID( "MapCheck.ChecksRan", "Map Check: %# registered check(s), %# issue(s) in %# ms", MapCheckRegistry::getCount(), count, stopwatch.getElapsed().toMilliseconds() );
        return count;
    }
} // namespace sw::editor

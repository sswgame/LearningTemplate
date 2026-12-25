#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorMapCheck.h"

#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/World/Object/GameObject/Serialization/SceneValidationIssuesSubsystem.h"

#include "Editor/Common/Asset/EditorContentScan.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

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

            /** @brief 활성 게임이 싣는 팩(`EditorPaths::collectGamePackFolders`)의 데이터 XML 을 에셋 id 로 모읍니다. 활성 게임이 없으면 비어 있습니다. */
            static void collectPackAssets( vector<string>& outListAsset )
            {
                const AssetPaths& assetPaths = editor::getSubsystem<AssetPaths>();
                vector<DiskPath>  listFile;
                for ( const DiskPath& dataFolder : EditorPaths::collectGamePackFolders( constant::path::kDefinitionsFolder ) ) // 데이터 폴더가 없는 팩은 검사할 것도 없다
                {
                    listFile.clear();
                    (void)EditorContentScan::collectFiles( dataFolder, ".xml", listFile, ScanDepth::Recursive );
                    for ( const DiskPath& file : listFile )
                    {
                        string assetID = assetPaths.toAssetID( file );
                        if ( assetID.empty() == false )
                            outListAsset.push_back( std::move( assetID ) );
                    }
                }
            }
        };
    } // namespace

    SW_DEFINE_EDITOR_EXTENSION_KIND( EditorMapCheckRegistration );

    EditorMapCheckReport::EditorMapCheckReport( const vector<string>& listPackAsset )
        : _pListPackAsset{ &listPackAsset }
        , _listIssue{}
    {
    }

    void EditorMapCheckReport::add( LogLevel severity, string_view label, string_view message )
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

    uint32 EditorMapCheck::runAll( GameObjectManager& manager )
    {
        using MapCheckRegistry = NamedEntryRegistry<EditorMapCheckRegistration>;
        const Stopwatch stopwatch;
        vector<string>  listPackAsset;
        EditorMapCheckInternal::collectPackAssets( listPackAsset );
        SceneValidationIssuesSubsystem& log   = manager.getSubsystem<SceneValidationIssuesSubsystem>();
        uint32                          count = 0;
        for ( uint32 index = 0; index < MapCheckRegistry::getCount(); ++index )
        {
            const EditorMapCheckRegistration& registration = MapCheckRegistry::getAt( index );
            EditorMapCheckReport              report{ listPackAsset };
            registration._pfnCheck( manager, report );
            log.replaceIssues( makeSourceID( registration._pID ), report.getIssues() );
            count += static_cast<uint32>( report.getIssues().size() );
        }
        SW_LOG_INFO_ID( "MapCheck.ChecksRan", "Map Check: %# registered check(s), %# issue(s) in %# ms", MapCheckRegistry::getCount(), count, stopwatch.getElapsed().toMilliseconds() );
        return count;
    }
} // namespace sw::editor

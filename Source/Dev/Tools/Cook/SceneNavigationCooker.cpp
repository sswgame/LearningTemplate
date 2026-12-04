#include "pch.h"

#include "Dev/Tools/Cook/SceneNavigationCooker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"

#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/SceneCooker.h"
#include "Dev/Tools/Diagnostics/DevSceneIterationAccess.h"

#include "Engine/Navigation/Component/NavMeshSurfaceComponent.h"
#include "Engine/Navigation/NavMeshAsset.h"
#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneDocument.h"

namespace sw
{
    namespace
    {
        struct SceneNavigationCookerInternal
        {
            static constexpr string_view kSceneSuffix = ".scene.xml";
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool SceneNavigationCooker::cookScene( const SceneEngineSubsystems& services, const AssetID& assetID, NavMeshAsset& outAsset )
    {
        const string_view sceneAssetPath = assetID.view();
        outAsset                         = NavMeshAsset{};
        SceneDocument document;
        if ( document.load( assetID, SerializeFormat::XML ) == false )
        {
            SW_LOG_ERROR_ID( "SceneNavigationCooker.NavmeshCookCouldNot", "Navmesh cook could not read scene '%#'", sceneAssetPath );
            return false;
        }
        Scene scene{ "NavMeshCook", services };
        if ( scene.instantiate( document ) == false || scene.getObjectManager() == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneNavigationCooker.NavmeshCookCouldNot2", "Navmesh cook could not build scene '%#'", sceneAssetPath );
            return false;
        }
        GameObjectManager&        manager    = *scene.getObjectManager();
        SceneNavigationSubsystem& navigation = manager.getSubsystem<SceneNavigationSubsystem>();
        vector<hashed_string>     listAgentType;
        manager.forEachComponentOfType<NavMeshSurfaceComponent>( DevSceneIterationAccess::getKey(), [&listAgentType]( NavMeshSurfaceComponent* pSurface )
        {
            if ( pSurface->getAgentTypes().empty() )
                listAgentType.push_back( hashed_string{} );
            for ( const hashed_string& agentType : pSurface->getAgentTypes() )
            {
                listAgentType.push_back( agentType );
            }
        } );
        // 매니저 순회는 순서를 약속하지 않는다. 쿠킹 항목이 방문 순서에 따라 달라지지 않게 이름순으로 정렬하고, 같은 에이전트 타입은 한 번만 베이크한다.
        VectorUtil::sort( listAgentType, []( const hashed_string& lhs, const hashed_string& rhs )
        {
            return lhs.view() < rhs.view();
        } );
        listAgentType.erase( std::unique( listAgentType.begin(), listAgentType.end() ), listAgentType.end() );
        bool bAll = true;
        for ( const hashed_string& agentType : listAgentType )
        {
            NavMeshAssetEntry entry;
            if ( navigation.makeCookedEntry( agentType, entry ) == false )
            {
                SW_LOG_ERROR_ID( "SceneNavigationCooker.NavmeshCookCouldNot3", "Navmesh cook could not bake agent type '%#' of scene '%#'", agentType.c_str(), sceneAssetPath );
                bAll = false;
                continue;
            }
            outAsset.setEntry( std::move( entry ) );
        }
        return bAll;
    }

    uint32 SceneNavigationCooker::cookAll( const SceneEngineSubsystems& services, const AbsolutePath& contentRoot, const AbsolutePath& cookedDir, const CookCache& cookCache, const uint64 reflectionDigest,
                                           uint32& outFailedCount )
    {
        using Internal            = SceneNavigationCookerInternal;
        const CookJobDesc    desc = CookJobDesc::make( "NavMesh", reflectionDigest ); // 베이크 설정(내비 설정 표)은 읽기로 입력에 들고, 씬을 짓는 타입 표는 여기다
        const CookPassResult pass = cookCache.cookEachSource( CookPassDesc{ contentRoot, cookedDir, { Internal::kSceneSuffix } }, [&]( const CookSourceFile& source, CookPassResult& inoutPass )
        {
            const string& relativePath = source.getAssetID();
            if ( SceneCooker::isEditorOnlyScene( relativePath ) )
                return;
            const string       outputID   = NavMeshAsset::makeCookedPath( relativePath );
            const AbsolutePath cookedPath = cookedDir.join( outputID );
            inoutPass.addOutput( cookCache.cookFile( desc, outputID, cookedPath, [&]()
            {
                // 표면은 지은 씬에서 찾는다. 프리팹 · 중첩 씬 안에만 있는 표면은 씬 글에 이름이 없다. 작업 안에서 지어 씬과 그 프리팹이 이 작업의 입력이 된다.
                NavMeshAsset asset;
                if ( cookScene( services, AssetID{ relativePath }, asset ) == false )
                    return CookOutputResult::Failed;
                if ( asset.getEntries().empty() )
                    return CookOutputResult::Skipped;
                if ( asset.saveToFile( cookedPath ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneNavigationCooker.NavmeshCookCouldNot4", "Navmesh cook could not write '%#'", cookedPath.c_str() );
                    return CookOutputResult::Failed;
                }
                SW_LOG_INFO_ID( "SceneNavigationCooker.CookedNavmeshAgentTypes", "Cooked navmesh '%#' (%# agent types)", cookedPath.c_str(), asset.getEntries().size() );
                return CookOutputResult::Written;
            } ) );
        } );
        outFailedCount += pass._failedCount;
        // 출력 루트가 빈 것은 같은 단계의 씬 쿠킹이 먼저 알린다(`SceneCooker.SceneCookNeedsOutput`).
        if ( pass._status == CookPassStatus::NoSourceRoot || pass._status == CookPassStatus::ListFailed )
            SW_LOG_ERROR_ID( "SceneNavigationCooker.SceneNavigationCookCould", "Scene navigation cook could not list '%#' - nothing is cooked", contentRoot.str() );
        else if ( pass._status == CookPassStatus::Ran )
            SW_LOG_INFO_ID( "SceneNavigationCooker.NavmeshCookReusedDDC", "Navmesh cook: %# reused from the DDC, %# cooked", pass._stats._reusedCount, pass._stats._cookedCount );
        return pass._stats.getWrittenCount();
    }
} // namespace sw

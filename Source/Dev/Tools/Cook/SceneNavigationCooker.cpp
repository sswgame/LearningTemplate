// 내비 표면(`NavMeshSurfaceComponent`)이 놓인 씬마다 `<씬 이름>.navmesh` 를 쓰는 쿠킹 단계입니다.
// 씬을 소스 그대로 세우고(플레이는 시작하지 않는다 — 플레이가 세우는 것 · 장애물은 들지 않는다) 런타임 베이크와 같은 함수(`SceneNavigationSubsystem::tryMakeCookedEntry` →
// `NavGeometryCollector::collectGeometry` · `NavMeshAsset::bakeAllTiles`)로 베이크하므로 두 길의 타일 바이트가 같습니다. 배포본은 그것을 팩에서 읽고, Dev 는 쿠킹 폴더를
// 마운트하지 않아 처음 쓸 때 베이크하고 DDC 에 남겨 다음 실행부터 읽습니다(`NavMeshAsset::tryLoadBakedTiles`).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/CookStage.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Engine/World/Navigation/Component/NavMeshSurfaceComponent.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

namespace sw
{
    namespace
    {
        struct SceneNavigationCooker
        {
            /**
             * @brief 씬 하나의 내비메시를 베이크해 @p outAsset 에 담습니다. 표면이 없거나 에디터만 여는 씬(`SceneSettings::_bEditorOnly`, 짓지 않는다)이면 true 이고 항목이 비었습니다.
             * @param services 쿠킹용 씬을 지을 엔진 서비스 묶음입니다. 런타임 씬과 같은 묶음을 받고, 전역 표를 다시 찾지 않습니다(`SceneCooker` 와 같음).
             * @return 씬을 읽지 못했거나 어느 종류를 베이크하지 못하면 false 입니다.
             */
            [[nodiscard]] static bool cookScene( const SceneEngineSubsystems& services, const AssetID& assetID, NavMeshAsset& outAsset )
            {
                const string_view sceneAssetPath = assetID.view();
                outAsset                         = NavMeshAsset{};
                SceneDocument document;
                if ( document.load( assetID, SerializeFormat::XML ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneNavigationCooker.NavmeshCookCouldNot", "Navmesh cook could not read scene '%#'", sceneAssetPath );
                    return false;
                }
                if ( document._sceneSettings._bEditorOnly )
                    return true; // 짓지 않는다 — 빈 결과라 `cookAll` 이 건너뛴다
                Scene scene{ "NavMeshCook", services };
                // 처음 켜진 데이터 레이어만 짓는다(`instantiateAllDataLayers` 가 아니다) — 런타임이 기동 때 모으는 기하와 입력 해시가 같아야 쿠킹본을 받는다. 처음 꺼진 레이어에만 있는
                // 표면 종류는 항목이 없어 아래에서 쿠킹을 지게 한다. 레이어별 내비(언리얼 World Partition 데이터 레이어 내비)는 지원하지 않는다.
                if ( scene.instantiate( document ) == false || scene.getObjectManager() == nullptr )
                {
                    SW_LOG_ERROR_ID( "SceneNavigationCooker.NavmeshCookCouldNot2", "Navmesh cook could not build scene '%#'", sceneAssetPath );
                    return false;
                }
                GameObjectManager&        manager    = *scene.getObjectManager();
                SceneNavigationSubsystem& navigation = manager.getSubsystem<SceneNavigationSubsystem>();
                vector<hashed_string>     listAgentType;
                navigation.collectSurfaceAgentTypes( listAgentType ); // 런타임이 쿠킹본을 기대하는 범위와 같은 판정(켜진 표면)
                // 매니저 순회는 순서를 약속하지 않는다. 쿠킹 항목이 방문 순서에 따라 달라지지 않게 이름순으로 정렬하고, 같은 에이전트 타입은 한 번만 베이크한다.
                VectorUtil::sortUnique( listAgentType, []( const hashed_string& lhs, const hashed_string& rhs )
                { return lhs.view() < rhs.view(); } );
                bool bAll = true;
                for ( const hashed_string& agentType : listAgentType )
                {
                    NavMeshAssetEntry entry;
                    if ( navigation.tryMakeCookedEntry( agentType, entry ) == false )
                    {
                        SW_LOG_ERROR_ID( "SceneNavigationCooker.NavmeshCookCouldNot3", "Navmesh cook could not bake agent type '%#' of scene '%#'", agentType.c_str(), sceneAssetPath );
                        bAll = false;
                        continue;
                    }
                    outAsset.setEntry( std::move( entry ) );
                }
                // 처음 꺼진 데이터 레이어에만 표면이 있는 종류는 위에서 굽지 않아 쿠킹본에 항목이 없다. 쿠킹 실행은 런타임에 굽지 않으므로(`SceneNavigationSubsystem::MeshPreparation`) 그 레이어를 켜도
                // 그 종류의 내비가 없고 다시 쿠킹해도 같다. 배포본에서 처음 드러나지 않게 쿠킹을 지게 한다. 처음 꺼진 레이어가 없는 씬은 한 번 더 짓지 않는다.
                if ( VectorUtil::containsBy<&SceneDataLayerDef::_bInitiallyActive>( document._sceneSettings._listDataLayer, false ) == false )
                    return bAll;
                Scene layeredScene{ "NavMeshCookLayers", services };
                if ( layeredScene.instantiateAllDataLayers( document ) == false || layeredScene.getObjectManager() == nullptr )
                {
                    SW_LOG_ERROR_ID( "SceneNavigationCooker.NavmeshCookCouldNot2", "Navmesh cook could not build scene '%#'", sceneAssetPath );
                    return false;
                }
                SceneNavigationSubsystem& layeredNavigation = layeredScene.getObjectManager()->getSubsystem<SceneNavigationSubsystem>();
                vector<hashed_string>     listLayeredAgentType;
                layeredNavigation.collectSurfaceAgentTypes( listLayeredAgentType );
                VectorUtil::sortUnique( listLayeredAgentType, []( const hashed_string& lhs, const hashed_string& rhs )
                { return lhs.view() < rhs.view(); } );
                for ( const hashed_string& agentType : listLayeredAgentType )
                {
                    // 항목 이름은 푼 종류 이름이다(빈 이름은 기본 종류) — 런타임이 항목을 찾는 이름과 같다.
                    const NavAgentTypeDef* pType = layeredNavigation.getSettings().findAgentType( agentType );
                    if ( pType == nullptr || outAsset.findEntry( pType->_name ) != nullptr )
                        continue;
                    SW_LOG_ERROR_ID( "SceneNavigationCooker.SurfaceOnlyInInactiveLayer",
                                     "씬 '%#': 에이전트 종류 '%#' 의 내비 표면이 처음 꺼진 데이터 레이어에만 있다 - 쿠킹본에 그 종류의 내비가 없어 레이어를 켜도 길을 찾지 못한다. 표면을 늘 켜진 오브젝트에 둔다",
                                     sceneAssetPath, pType->_name.c_str() );
                    bAll = false;
                }
                return bAll;
            }

            /**
             * @brief 콘텐츠 루트 아래의 모든 씬(`*.scene.xml`) 가운데 표면이 있는 것을 `<스테이징>/<씬 경로의 .navmesh>` 로 씁니다.
             * @details 씬마다 작업 하나로 베이크한다(씬 · 프리팹 · 메시 등 씬을 세우며 읽은 것이 입력이다).
             */
            static CookStageResult cookAll( const CookStageContext& context )
            {
                const CookCache&    cookCache = context._cookCache;
                const AbsolutePath& cookedDir = context._cookedDir;
                const CookJobDesc   desc      = CookJobDesc::make( CookerID::NavMesh, context._reflectionDigest ); // 베이크 설정(내비 설정 표)은 읽기로 입력에 들고, 씬을 짓는 타입 표는 여기다
                vector<string_view> listSourceSuffix;
                CookSourceRules::appendSourceSuffixes( SceneDocument::kAssetType, listSourceSuffix );
                const CookCache::PassResult pass = cookCache.cookEachSource( CookPassDesc{ context._contentRoot, cookedDir, listSourceSuffix }, [&]( const CookSourceFile& source, CookCache::PassResult& inoutPass )
                {
                    const string&      relativePath = source.getAssetID();
                    const string       outputID     = NavMeshAsset::makeCookedPath( relativePath );
                    const AbsolutePath cookedPath   = cookedDir.join( outputID );
                    inoutPass.addOutput( cookCache.cookFile( desc, outputID, cookedPath, [&]
                    {
                        // 표면은 지은 씬에서 찾는다. 프리팹 · 중첩 씬 안에만 있는 표면은 씬 글에 이름이 없다. 작업 안에서 지어 씬과 그 프리팹이 이 작업의 입력이 된다.
                        NavMeshAsset asset;
                        if ( cookScene( context._sceneServices, AssetID{ relativePath }, asset ) == false )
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
                CookStageResult             result;
                result._writtenCount = pass.report( "Navmesh cook", context._contentRoot, result._failedCount );
                return result;
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( CookStage, navmeshes, "navmeshes", 400, SW_FALSE, &SceneNavigationCooker::cookAll );
} // namespace sw

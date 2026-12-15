/**
 * @file HousingPlotComponentDevCommands.cpp
 * @brief `HousingPlotComponent` 의 개발 명령 · 자동화 감시 값 · 맵 검사(데이터 검증 등록 `DataValidator`)입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"

#include "Foundation/Reflection/DataValidator.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct HousingPlotComponentDevCommandsInternal
        {
            /** @brief `Housing.Placement` 는 정수 cm 로 적는다. */
            static constexpr float32 kCentimeterPerMeter = 100.0f;

            /** @brief 활성 씬에서 이름 @p objectName 의 열린 부지입니다(`AutomationTarget` 규칙 — 같은 이름이 여럿이면 `Name[N]` 을 요구한다). 없으면 그 까닭입니다. */
            static expected<HousingPlotComponent*, DevCommandFailure> findPlot( const string& objectName )
            {
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( objectName );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( toString( found.error() ) );
                HousingPlotComponent* pPlot = ( *found )->getComponent<HousingPlotComponent>();
                if ( pPlot == nullptr || pPlot->isStarted() == false )
                {
                    StringBuilder<constant::buffer::kMax256> reply;
                    reply.appendFormat( "'%#' has no open housing plot", objectName );
                    return DevCommandFailure::make( reply.view() );
                }
                return pPlot;
            }

            /** @brief `<x> <z> <level> <yawDegrees> [free]` 를 @p first 자리부터 읽습니다. 날 변환(부지 기준)과 모드입니다. 개수는 명령 입구가 사용법 글로 이미 봤다. */
            [[nodiscard]] static bool readTransform( const vector<string>& listArgument, size_t first, HousingTransform& outTransform, HousingPlacementMode& outMode )
            {
                float32    yawDegrees = 0.0f;
                const bool bRead      = StringUtil::parseFloat( listArgument[first], outTransform._position._x ) && StringUtil::parseFloat( listArgument[first + 1], outTransform._position._y ) &&
                                   StringUtil::parseInt( listArgument[first + 2], outTransform._level ) && StringUtil::parseFloat( listArgument[first + 3], yawDegrees );
                if ( bRead == false )
                    return false;
                outTransform._yaw = yawDegrees * MathUtil::kDegreeToRadian;
                outMode           = HousingPlacementMode::Grid;
                if ( listArgument.size() == first + 5 )
                {
                    if ( listArgument[first + 4] != "free" )
                        return false;
                    outMode = HousingPlacementMode::Free;
                }
                return true;
            }

            /** @brief @p prefix 뒤에 결과 · 배치 수 · 자금을 적은 한 줄입니다. Ok 가 아니면 그 줄을 까닭으로 실패한다(거절을 보는 시나리오는 expect="Failed" 와 `Housing.LastResult`). */
            static DevCommandResult describe( const HousingPlotComponent& plot, HousingPlaceResult result, string_view prefix )
            {
                StringBuilder<constant::buffer::kMax256> resultBuilder;
                resultBuilder.appendFormat( "%#%# placements %# funds %#", prefix, getEnumName( result ), plot.getLayout().getPlacements().size(), plot.getFunds() );
                if ( result != HousingPlaceResult::Ok )
                    return DevCommandFailure::make( resultBuilder.view() );
                return DevCommandReply::ok( string( resultBuilder.view() ) );
            }

            /** @brief 배치 id 인자입니다(1 이상). */
            [[nodiscard]] static bool readPlacementID( const string& argument, uint32& outPlacementID )
            {
                int32 value = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( argument, 1, MathUtil::kMaxInt32, value ) == false )
                    return false;
                outPlacementID = static_cast<uint32>( value );
                return true;
            }

            /** @brief `housing.preview <plot> <part> <x> <z> <level> <yawDegrees> [free]` — 고스트를 세우고 까닭을 답한다. */
            static DevCommandResult runPreview( const vector<string>& listArgument )
            {
                HousingCandidate candidate;
                if ( readTransform( listArgument, 2, candidate._transform, candidate._mode ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*, DevCommandFailure> plot = findPlot( listArgument[0] );
                if ( plot.has_value() == false )
                    return unexpected<DevCommandFailure>( plot.error() );
                HousingPlotComponent* const pPlot              = *plot;
                candidate._partID                              = hashed_string( listArgument[1] );
                const HousingPlaceCheck                  check = pPlot->previewPlacement( candidate );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "%# at %#,%# level %# cost %#", getEnumName( check._result ), check._transform._position._x, check._transform._position._y, check._transform._level, check._cost );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief `housing.place <plot> <part> <x> <z> <level> <yawDegrees> [free]` */
            static DevCommandResult runPlace( const vector<string>& listArgument )
            {
                HousingCandidate candidate;
                if ( readTransform( listArgument, 2, candidate._transform, candidate._mode ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*, DevCommandFailure> plot = findPlot( listArgument[0] );
                if ( plot.has_value() == false )
                    return unexpected<DevCommandFailure>( plot.error() );
                HousingPlotComponent* const pPlot               = *plot;
                candidate._partID                               = hashed_string( listArgument[1] );
                uint32                                   newID  = 0;
                const HousingPlaceResult                 result = pPlot->place( candidate, newID );
                StringBuilder<constant::buffer::kMax256> prefixBuilder;
                prefixBuilder.appendFormat( "id %# - ", newID );
                return describe( *pPlot, result, prefixBuilder.view() );
            }

            /**
             * @brief `housing.fill <plot> <part> <level>` — 층 @p level 의 칸마다(가운데, 격자 · 요 0) 부품을 놓아 본다. 대량 가구 부하 시나리오의 입력이다.
             * @details 놓인 수와 마지막 결과를 답한다. 겹침 · 받침 · 값이 막은 칸은 건너뛴다(규칙은 `place` 그대로 — 우회하지 않는다).
             */
            static DevCommandResult runFill( const vector<string>& listArgument )
            {
                int32 level = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[2], 0, MathUtil::kMaxInt32, level ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*, DevCommandFailure> plot = findPlot( listArgument[0] );
                if ( plot.has_value() == false )
                    return unexpected<DevCommandFailure>( plot.error() );
                HousingPlotComponent* const pPlot    = *plot;
                const HousingPlotDesc&      settings = pPlot->getLayout().getSettings();
                const HousingPartCatalog&   catalog  = *pPlot->getLayout().getCatalog(); // 열린 부지는 카탈로그가 있다(findPlot 이 본다)
                const HousingPartDef*       pPart    = catalog.findPart( hashed_string( listArgument[1] ) );
                if ( pPart == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "housing: no part '%#' in the plot's catalog", listArgument[1] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                const float32    cellSize = catalog.getRoot()._cellSize;
                HousingCandidate candidate;
                candidate._partID           = pPart->_id;
                candidate._mode             = HousingPlacementMode::Grid;
                candidate._transform._level = level;
                uint32             placed   = 0;
                HousingPlaceResult result   = HousingPlaceResult::Ok;
                // 부품 크기 걸음으로 칸을 덮는다(회전 0) — 놓이는 수가 부지 크기로 정해진다(시나리오가 수를 본다).
                for ( int32 z = 0; z + pPart->_sizeZ <= settings._sizeZ; z += pPart->_sizeZ )
                {
                    for ( int32 x = 0; x + pPart->_sizeX <= settings._sizeX; x += pPart->_sizeX )
                    {
                        candidate._transform._position = float2{ ( static_cast<float32>( x ) + static_cast<float32>( pPart->_sizeX ) * 0.5f ) * cellSize,
                                                                 ( static_cast<float32>( z ) + static_cast<float32>( pPart->_sizeZ ) * 0.5f ) * cellSize };
                        uint32 newID                   = 0;
                        result                         = pPlot->place( candidate, newID );
                        placed += result == HousingPlaceResult::Ok ? 1 : 0;
                    }
                }
                // 막힌 칸은 건너뛰므로 마지막 결과가 아니라 놓인 수로 판정한다. 하나도 못 놓았으면 실패다.
                StringBuilder<constant::buffer::kMax256> prefixBuilder;
                prefixBuilder.appendFormat( "filled %# - ", placed );
                const DevCommandResult described = describe( *pPlot, result, prefixBuilder.view() );
                const string_view      line      = described.has_value() ? described->toString() : string_view{ described.error()._reason };
                if ( placed == 0 )
                    return DevCommandFailure::make( line );
                return DevCommandReply::ok( string{ line } );
            }

            /** @brief `housing.remove <plot> <placementID>` */
            static DevCommandResult runRemove( const vector<string>& listArgument )
            {
                uint32 placementID = 0;
                if ( readPlacementID( listArgument[1], placementID ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*, DevCommandFailure> plot = findPlot( listArgument[0] );
                if ( plot.has_value() == false )
                    return unexpected<DevCommandFailure>( plot.error() );
                HousingPlotComponent* const pPlot = *plot;
                return describe( *pPlot, pPlot->remove( placementID ), {} );
            }

            /** @brief `housing.move <plot> <placementID> <x> <z> <level> <yawDegrees> [free]` */
            static DevCommandResult runMove( const vector<string>& listArgument )
            {
                uint32               placementID = 0;
                HousingTransform     transform;
                HousingPlacementMode mode           = HousingPlacementMode::Grid;
                const bool           bArgumentsRead = readPlacementID( listArgument[1], placementID ) && readTransform( listArgument, 2, transform, mode );
                if ( bArgumentsRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*, DevCommandFailure> plot = findPlot( listArgument[0] );
                if ( plot.has_value() == false )
                    return unexpected<DevCommandFailure>( plot.error() );
                HousingPlotComponent* const pPlot = *plot;
                return describe( *pPlot, pPlot->move( placementID, transform, mode ), {} );
            }

            /** @brief `housing.save <plot> <file>` — 부지 상태를 절대 경로(시나리오의 `{out}/…`)에 쓴다. */
            static DevCommandResult runSave( const vector<string>& listArgument )
            {
                const expected<AbsolutePath, DevCommandFailure> readPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[1] );
                if ( readPath.has_value() == false )
                    return DevCommandFailure::make( readPath.error()._reason );
                const AbsolutePath&                                      path = *readPath;
                const expected<HousingPlotComponent*, DevCommandFailure> plot = findPlot( listArgument[0] );
                if ( plot.has_value() == false )
                    return unexpected<DevCommandFailure>( plot.error() );
                HousingPlotComponent* const pPlot = *plot;
                if ( saveToFile( *pPlot, path ) == false )
                    return DevCommandFailure::make( "housing: save failed (see the log)" );
                StringBuilder<constant::buffer::kMax512> replyBuilder;
                replyBuilder.appendFormat( "housing: saved %#", path.str() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief `housing.load <plot> <file>` — 부지 상태를 바꾸고 뷰를 다시 세운다. */
            static DevCommandResult runLoad( const vector<string>& listArgument )
            {
                const expected<AbsolutePath, DevCommandFailure> readPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[1] );
                if ( readPath.has_value() == false )
                    return DevCommandFailure::make( readPath.error()._reason );
                const AbsolutePath&                                      path = *readPath;
                const expected<HousingPlotComponent*, DevCommandFailure> plot = findPlot( listArgument[0] );
                if ( plot.has_value() == false )
                    return unexpected<DevCommandFailure>( plot.error() );
                HousingPlotComponent* const pPlot = *plot;
                if ( loadFromFile( *pPlot, path ) == false )
                    return DevCommandFailure::make( "housing: load failed (see the log)" );
                StringBuilder<constant::buffer::kMax512> replyBuilder;
                replyBuilder.appendFormat( "housing: loaded %#", path.str() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static const HousingPlotComponent* findTarget( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return query.findTargetComponent<HousingPlotComponent>( "housing plot", outValue );
            }

            /** @brief 감시 값 `Housing.PlacementCount` 입니다. */
            [[nodiscard]] static bool readPlacementCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pPlot->getLayout().getPlacements().size() ) );
                return true;
            }

            /** @brief 감시 값 `Housing.ViewCount` 입니다. 서 있는 부품 뷰 수(배치 수와 같아야 한다). */
            [[nodiscard]] static bool readViewCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pPlot->getViewCount() ) );
                return true;
            }

            /** @brief 감시 값 `Housing.Funds` 입니다. 카탈로그 통화의 잔액입니다. */
            [[nodiscard]] static bool readFunds( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pPlot->getFunds() ) );
                return true;
            }

            /** @brief 감시 값 `Housing.LastResult` 입니다. 마지막 미리보기 · 편집의 결과 이름(배치 불가 까닭)입니다. */
            [[nodiscard]] static bool readLastResult( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setEnum( pPlot->getLastResult() );
                return true;
            }

            /** @brief 감시 값 `Housing.GhostPlaceable` 입니다. 고스트가 서 있고 놓을 수 있으면 1 입니다. */
            [[nodiscard]] static bool readGhostPlaceable( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setNumber( pPlot->isGhostPlaceable() ? 1.0 : 0.0 );
                return true;
            }

            /** @brief 감시 값 `Housing.LandBound` 입니다. 부지가 판 상태의 공유 땅을 차지했으면 1 입니다. */
            [[nodiscard]] static bool readLandBound( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setNumber( pPlot->getLayout().hasClaimedLand() ? 1.0 : 0.0 );
                return true;
            }

            /** @brief 감시 값 `Housing.Placement` 입니다. 배치 id `key` 의 "x(cm) z(cm) 층 요(도)" 입니다(스냅 결과). 없는 id 면 값이 없습니다. */
            [[nodiscard]] static bool readPlacement( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                uint32                  placementID = 0;
                const HousingPlacement* pPlacement  = readPlacementID( string( query._key ), placementID ) ? pPlot->getLayout().findPlacement( placementID ) : nullptr;
                if ( pPlacement == nullptr )
                {
                    outValue.setText( "no such placement" );
                    return false;
                }
                // 정수(cm · 도)로 적는다 — 실수 표기가 바뀌어도 시나리오의 글 비교가 흔들리지 않는다.
                const HousingTransform&                  transform = pPlacement->_transform;
                const int32                              xCm       = MathUtil::roundToInt<int32>( transform._position._x * kCentimeterPerMeter );
                const int32                              zCm       = MathUtil::roundToInt<int32>( transform._position._y * kCentimeterPerMeter );
                const int32                              yawDegree = MathUtil::roundToInt<int32>( transform._yaw * MathUtil::kRadianToDegree );
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%# %# %# %#", xCm, zCm, transform._level, yawDegree );
                outValue.setText( textBuilder.view() );
                return true;
            }

            /**
             * @brief 부지 상태(배치 · 지갑, 디렉터 상태 바이트 `writeState`)를 파일에 씁니다(`housing.save` · 시나리오). 실패하면 까닭을 남기고 false 입니다.
             * @details 플레이어의 부지는 게임 상태 세이브(`SaveGameSubsystem` → 로컬 저장 슬롯, 언리얼 `SaveGameToSlot` 자리)로만 디스크에 간다. 이 길은 개발 기능 DLL 에만 있다.
             */
            [[nodiscard]] static bool saveToFile( const HousingPlotComponent& plot, const AbsolutePath& absolutePath )
            {
                Archive archive;
                plot.writeState( archive );
                if ( FileUtil::writeFile( absolutePath, archive.getData(), archive.getSize(), FileWriteParams{ FileSyncMode::Durable } ).has_value() )
                    return true;
                SW_LOG_ERROR_ID( "HousingPlot.SaveWriteFailed", "Housing plot '%#': cannot write '%#'", plot.getSettings()._plotID.c_str(), absolutePath.str() );
                return false;
            }

            /**
             * @brief 파일의 부지 상태로 바꿉니다. 읽지 못하면 까닭을 남기고 지금 상태를 그대로 둡니다.
             * @details 읽은 뒤는 상태 코덱과 같은 길(`onStateApplied` — 뷰를 걷고 플러시를 잡는다)로 마친다. 세이브를 읽는 길과 다시 세우기가 같다.
             */
            [[nodiscard]] static bool loadFromFile( HousingPlotComponent& plot, const AbsolutePath& absolutePath )
            {
                const utf8* const pPlotID = plot.getSettings()._plotID.c_str();
                if ( plot.getNetRole() == HousingNetRole::Client )
                {
                    SW_LOG_ERROR_ID( "HousingPlot.LoadOnClient", "Housing plot '%#': a network client cannot load a layout - the server owns the plot state", pPlotID );
                    return false;
                }
                vector<uint8> bytes;
                if ( FileUtil::readFile( absolutePath, bytes ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "HousingPlot.LoadReadFailed", "Housing plot '%#': cannot read '%#'", pPlotID, absolutePath.str() );
                    return false;
                }
                Archive archive( bytes.data(), bytes.size() );
                if ( plot.readState( archive ) == false )
                {
                    SW_LOG_ERROR_ID( "HousingPlot.StateNotRestored", "Housing plot '%#': '%#' could not be read - the plot keeps its current layout", pPlotID, absolutePath.str() );
                    return false;
                }
                plot.onStateApplied( true );
                return true;
            }

            /** @brief 맵 검사 등록 줄의 검증 함수입니다: 카탈로그를 읽을 수 있는지, 부품마다 스냅 지점이 맞고 부지에 들어가는지, 같은 씬의 다른 부지와 겹치지 않는지 봅니다. */
            static void validatePlot( const void* pInstance, ValidationContext& context )
            {
                const HousingPlotComponent& plot     = *static_cast<const HousingPlotComponent*>( pInstance );
                const HousingPlotDesc&      settings = plot.getSettings();
                if ( plot.hasGhostPrefabs() == false )
                    context.addError( "both ghost prefabs are required" );
                const AssetRef<HousingPartCatalog>& partCatalog = plot.getPartCatalogRef();
                if ( partCatalog.empty() )
                {
                    context.addError( "no part catalog" );
                    return;
                }
                const shared_ptr<const HousingPartCatalog> pCatalog = partCatalog.acquire().snapshot();
                if ( pCatalog == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "part catalog '%#' cannot be loaded", partCatalog.path() );
                    context.addError( textBuilder.view() );
                    return;
                }
                // 스냅 지점 · 판: 카탈로그 읽기와 같은 검사다(읽기를 지난 카탈로그는 비어 있다 — 핫 리로드 전 편집 사본을 보는 길이 같다).
                vector<string> listProblem;
                for ( const HousingPartDef& part : pCatalog->getParts() )
                {
                    (void)pCatalog->validatePart( part, listProblem );
                    const bool bFits        = part._sizeX <= settings._sizeX && part._sizeZ <= settings._sizeZ;
                    const bool bFitsRotated = part._sizeZ <= settings._sizeX && part._sizeX <= settings._sizeZ;
                    if ( bFits == false && bFitsRotated == false )
                    {
                        StringBuilder<constant::buffer::kMax256> textBuilder;
                        textBuilder.appendFormat( "part '%#' (%#x%#) never fits this %#x%# plot", part._id.c_str(), part._sizeX, part._sizeZ, settings._sizeX, settings._sizeZ );
                        listProblem.push_back( string( textBuilder.view() ) );
                    }
                }
                for ( const string& problem : listProblem )
                {
                    context.addError( problem );
                }
                // 부지 경계: 같은 씬의 다른 부지와 겹치거나 같은 id 를 쓰면 세이브가 남의 부지에 들어간다.
                const GameObject* pOwner = plot.getOwner();
                if ( pOwner == nullptr )
                    return;
                if ( pOwner->getPrimarySceneComponent() == nullptr )
                {
                    context.addError( "the plot object needs a scene component - its position is the plot origin" );
                    return;
                }
                const GameObjectManager* pManager = pOwner->getManager();
                if ( pManager == nullptr )
                    return;
                const float32 cellSize = pCatalog->getRoot()._cellSize;
                const float3  origin   = plot.getPlotOrigin();
                for ( const HousingPlotComponent* pOther : pManager->getComponentRegistry().getAll<HousingPlotComponent>() )
                {
                    const GameObject* pOtherOwner   = pOther->getOwner();
                    const bool        bOtherHasRoot = pOtherOwner != nullptr && pOtherOwner->getPrimarySceneComponent() != nullptr;
                    if ( pOther == &plot || bOtherHasRoot == false )
                        continue; // 루트가 없는 부지는 제 검증이 알린다
                    const HousingPlotDesc& otherSettings = pOther->getSettings();
                    if ( otherSettings._plotID == settings._plotID )
                    {
                        StringBuilder<constant::buffer::kMax256> textBuilder2;
                        textBuilder2.appendFormat( "plot id '%#' is also used by another plot in this scene", settings._plotID.c_str() );
                        context.addError( textBuilder2.view() );
                    }
                    const float3 otherOrigin = pOther->getPlotOrigin();
                    const bool   bSeparateX  = origin._x + static_cast<float32>( settings._sizeX ) * cellSize <= otherOrigin._x + MathUtil::kCoarseEpsilon ||
                                            otherOrigin._x + static_cast<float32>( otherSettings._sizeX ) * cellSize <= origin._x + MathUtil::kCoarseEpsilon;
                    const bool bSeparateZ = origin._z + static_cast<float32>( settings._sizeZ ) * cellSize <= otherOrigin._z + MathUtil::kCoarseEpsilon ||
                                            otherOrigin._z + static_cast<float32>( otherSettings._sizeZ ) * cellSize <= origin._z + MathUtil::kCoarseEpsilon;
                    if ( bSeparateX == false && bSeparateZ == false )
                    {
                        StringBuilder<constant::buffer::kMax256> textBuilder;
                        textBuilder.appendFormat( "plot '%#' overlaps plot '%#'", settings._plotID.c_str(), otherSettings._plotID.c_str() );
                        context.addError( textBuilder.view() );
                    }
                }
            }
        };
    } // namespace

    SW_DEV_COMMAND( HousingPreview, "housing.preview", "housing.preview <plot> <part> <x> <z> <level> <yawDegrees> [free]", "Show the ghost of a part on a housing plot and why it can or cannot go there",
                    &HousingPlotComponentDevCommandsInternal::runPreview );
    SW_DEV_COMMAND( HousingPlace, "housing.place", "housing.place <plot> <part> <x> <z> <level> <yawDegrees> [free]", "Place a catalog part on a housing plot (snap, cost)", &HousingPlotComponentDevCommandsInternal::runPlace );
    SW_DEV_COMMAND( HousingFill, "housing.fill", "housing.fill <plot> <part> <level>", "Try a part at the centre of every cell of one level (bulk furniture load)", &HousingPlotComponentDevCommandsInternal::runFill );
    SW_DEV_COMMAND( HousingRemove, "housing.remove", "housing.remove <plot> <placementID>", "Remove a placement from a housing plot and refund it", &HousingPlotComponentDevCommandsInternal::runRemove );
    SW_DEV_COMMAND( HousingMove, "housing.move", "housing.move <plot> <placementID> <x> <z> <level> <yawDegrees> [free]", "Move a placement on a housing plot", &HousingPlotComponentDevCommandsInternal::runMove );
    SW_DEV_COMMAND( HousingSave, "housing.save", "housing.save <plot> <file>", "Write a housing plot's layout and funds to a file", &HousingPlotComponentDevCommandsInternal::runSave );
    SW_DEV_COMMAND( HousingLoad, "housing.load", "housing.load <plot> <file>", "Replace a housing plot's layout and funds from a file and rebuild its parts", &HousingPlotComponentDevCommandsInternal::runLoad );
    SW_AUTOMATION_QUERY_WATCH( housingPlacementCount, "Housing.PlacementCount", "Placements on the target housing plot", &HousingPlotComponentDevCommandsInternal::readPlacementCount, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( housingViewCount, "Housing.ViewCount", "Part objects standing for the target housing plot", &HousingPlotComponentDevCommandsInternal::readViewCount, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( housingFunds, "Housing.Funds", "Balance of the target housing plot's wallet", &HousingPlotComponentDevCommandsInternal::readFunds, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( housingLastResult, "Housing.LastResult", "Result of the target housing plot's last preview or edit", &HousingPlotComponentDevCommandsInternal::readLastResult, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( housingGhostPlaceable, "Housing.GhostPlaceable", "1 when the target housing plot's ghost stands where the part can go", &HousingPlotComponentDevCommandsInternal::readGhostPlaceable, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( housingLandBound, "Housing.LandBound", "1 when the target housing plot claimed its cells on the shared land", &HousingPlotComponentDevCommandsInternal::readLandBound, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( housingPlacement, "Housing.Placement", "\"xCm zCm level yawDegrees\" of placement id key on the target housing plot", &HousingPlotComponentDevCommandsInternal::readPlacement, true, true, Simulation );
    SW_STATIC_REGISTRATION( dataValidator, DataValidator, DataValidatorRegistrar, HousingPlot, "HousingPlotComponent", &findStaticType<HousingPlotComponent>, nullptr,
                            &HousingPlotComponentDevCommandsInternal::validatePlot );

} // namespace sw

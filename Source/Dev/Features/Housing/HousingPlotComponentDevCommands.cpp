/**
 * @file HousingPlotComponentDevCommands.cpp
 * @brief `HousingPlotComponent` 의 개발 명령 · 자동화 감시 값 · 맵 검사(데이터 검증 등록 `DataValidator`)입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"

#include "Foundation/Reflection/DataValidator.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHousingPlotDevCommandsField{};
        template <>
        constexpr PrivateField<&HousingPlotComponent::_partCatalog> kHousingPlotDevCommandsField<struct PartCatalog>{};
        template <>
        constexpr PrivateField<&HousingPlotComponent::_ghostPlaceablePrefab> kHousingPlotDevCommandsField<struct GhostPlaceablePrefab>{};
        template <>
        constexpr PrivateField<&HousingPlotComponent::_ghostBlockedPrefab> kHousingPlotDevCommandsField<struct GhostBlockedPrefab>{};

        struct HousingPlotComponentDevCommandsInternal
        {
            /** @brief `Housing.Placement` 는 정수 cm 로 적는다. */
            static constexpr float32 kCentimeterPerMeter = 100.0f;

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

            /** @brief 결과 · 배치 수 · 자금을 적은 한 줄입니다. */
            static DevCommandReply describe( const HousingPlotComponent& plot, HousingPlaceResult result )
            {
                return DevCommandReply::okFormat( "%# placements %# funds %#", EnumNameCache::getEnumName( result ), plot.getLayout().getPlacements().size(), plot.getFunds() );
            }

            /** @brief `describe` 한 줄이 답입니다. Ok 가 아니면 그 줄을 까닭으로 실패한다(거절을 보는 시나리오는 expect="Failed" 와 `Housing.LastResult`). */
            static DevCommandResult makeResult( const HousingPlotComponent& plot, HousingPlaceResult result )
            {
                return DevCommandReply::okOrFailure( result == HousingPlaceResult::Ok, describe( plot, result ).toString() );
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
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                HousingPlotComponent* const pPlot      = *plot;
                candidate._partID                      = hashed_string( listArgument[1] );
                const HousingPlacementValidation check = pPlot->previewPlacement( candidate );
                return DevCommandReply::okFormat( "%# at %#,%# level %# cost %#", EnumNameCache::getEnumName( check._result ), check._transform._position._x, check._transform._position._y, check._transform._level, check._cost );
            }

            /** @brief `housing.place <plot> <part> <x> <z> <level> <yawDegrees> [free]` */
            static DevCommandResult runPlace( const vector<string>& listArgument )
            {
                HousingCandidate candidate;
                if ( readTransform( listArgument, 2, candidate._transform, candidate._mode ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                HousingPlotComponent* const pPlot = *plot;
                candidate._partID                 = hashed_string( listArgument[1] );
                uint32                   newID    = 0;
                const HousingPlaceResult result   = pPlot->place( candidate, newID );
                return DevCommandReply::okOrFailureFormat( result == HousingPlaceResult::Ok, "id %# - %#", newID, describe( *pPlot, result ) );
            }

            /**
             * @brief `housing.fill <plot> <part> <level> [count]` — 층 @p level 의 칸마다(가운데, 격자 · 요 0) 부품을 놓아 본다. `count` 개를 놓으면 멈춘다(없으면 끝까지). 대량 가구 부하 시나리오의 입력이다.
             * @details 놓인 수와 마지막 결과를 답한다. 겹침 · 받침 · 값이 막은 칸은 건너뛴다(규칙은 `place` 그대로 — 우회하지 않는다).
             */
            static DevCommandResult runFill( const vector<string>& listArgument )
            {
                int32 level    = 0;
                int32 maxCount = MathUtil::kMaxInt32;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[2], 0, MathUtil::kMaxInt32, level ) == false )
                    return DevCommandFailure::invalidArguments();
                if ( listArgument.size() == 4 && DevCommandRegistrySubsystem::readIntArgument( listArgument[3], 1, MathUtil::kMaxInt32, maxCount ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                HousingPlotComponent* const pPlot   = *plot;
                const HousingLayout&        layout  = pPlot->getLayout();
                const HousingPartCatalog&   catalog = *layout.getCatalog(); // 열린(시작한) 부지는 카탈로그가 있다
                const HousingPartDef*       pPart   = catalog.findPart( hashed_string( listArgument[1] ) );
                if ( pPart == nullptr )
                    return DevCommandFailure::makeFormat( "housing: no part '%#' in the plot's catalog", listArgument[1] );
                const float32    cellSize = catalog.getRoot()._cellSize;
                HousingCandidate candidate;
                candidate._partID           = pPart->_id;
                candidate._mode             = HousingPlacementMode::Grid;
                candidate._transform._level = level;
                int32              placed   = 0;
                HousingPlaceResult result   = HousingPlaceResult::Ok;
                // 부품 크기 걸음으로 칸을 덮는다(회전 0) — 놓이는 수가 부지 크기로 정해진다(시나리오가 수를 본다).
                for ( int32 z = 0; z + pPart->_sizeZ <= layout.getSizeZ() && placed < maxCount; z += pPart->_sizeZ )
                {
                    for ( int32 x = 0; x + pPart->_sizeX <= layout.getSizeX() && placed < maxCount; x += pPart->_sizeX )
                    {
                        candidate._transform._position = float2{ ( static_cast<float32>( x ) + static_cast<float32>( pPart->_sizeX ) * 0.5f ) * cellSize,
                                                                 ( static_cast<float32>( z ) + static_cast<float32>( pPart->_sizeZ ) * 0.5f ) * cellSize };
                        uint32 newID                   = 0;
                        result                         = pPlot->place( candidate, newID );
                        placed += result == HousingPlaceResult::Ok ? 1 : 0;
                    }
                }
                // 막힌 칸은 건너뛰므로 마지막 결과가 아니라 놓인 수로 판정한다. 하나도 못 놓았으면 실패다.
                return DevCommandReply::okOrFailureFormat( placed != 0, "filled %# - %#", placed, describe( *pPlot, result ) );
            }

            /** @brief `housing.remove <plot> <placementID>` */
            static DevCommandResult runRemove( const vector<string>& listArgument )
            {
                uint32 placementID = 0;
                if ( readPlacementID( listArgument[1], placementID ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                HousingPlotComponent* const pPlot  = *plot;
                const HousingPlaceResult    result = pPlot->remove( placementID );
                return makeResult( *pPlot, result );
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
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                HousingPlotComponent* const pPlot  = *plot;
                const HousingPlaceResult    result = pPlot->move( placementID, transform, mode );
                return makeResult( *pPlot, result );
            }

            /** @brief `housing.guest <plot> <guestNumber>` */
            static DevCommandResult runGuest( const vector<string>& listArgument )
            {
                int32 guestNumber = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, MathUtil::kMaxInt32, guestNumber ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                HousingPlotComponent* const pPlot  = *plot;
                const HousingPlaceResult    result = pPlot->receiveGuest( static_cast<uint64>( guestNumber ) );
                return makeResult( *pPlot, result );
            }

            /** @brief 가구 일의 결과 한 줄입니다. Ok 가 아니면 실패다(거절을 보는 시나리오는 expect="Failed" 와 `Housing.LastUse`). */
            static DevCommandResult makeUseResult( HousingUseResult result ) { return DevCommandReply::okOrFailure( result == HousingUseResult::Ok, string( EnumNameCache::getEnumName( result ) ) ); }

            /** @brief `<plot> <placementID>` 를 읽어 시작한 부지와 배치 id 를 냅니다. */
            [[nodiscard]] static expected<HousingPlotComponent*, DevCommandFailure> readFurniture( const vector<string>& listArgument, uint32& outPlacementID )
            {
                if ( readPlacementID( listArgument[1], outPlacementID ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                return *plot;
            }

            /** @brief `housing.use <plot> <placementID>` */
            static DevCommandResult runUse( const vector<string>& listArgument )
            {
                uint32                                                   placementID = 0;
                const expected<HousingPlotComponent*, DevCommandFailure> plot        = readFurniture( listArgument, placementID );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                return makeUseResult( ( *plot )->use( placementID ) );
            }

            /** @brief `housing.idle <plot> <hours>` — @p hours 시간 뒤의 시각으로 방치 보상을 받는다(기다리지 않고 쌓인 양을 본다). */
            static DevCommandResult runIdle( const vector<string>& listArgument )
            {
                int32 hours = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 0, static_cast<int32>( MathUtil::kMaxInt32 / constant::time::kSecondsPerHour ), hours ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                const int64 later  = DeterministicRunUtil::nowUnixMilliseconds().toSeconds() + static_cast<int64>( hours ) * constant::time::kSecondsPerHour;
                const int32 amount = ( *plot )->claimIdleReward( later );
                return DevCommandReply::okFormat( "idle %# funds %#", amount, ( *plot )->getFunds() );
            }

            /** @brief `housing.deposit <plot> <placementID> <item> <count>` · `housing.withdraw …` */
            template <HousingUseResult ( HousingPlotComponent::*Transfer )( uint32, const hashed_string&, int32 )>
            static DevCommandResult runTransfer( const vector<string>& listArgument )
            {
                int32 count = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[3], 1, MathUtil::kMaxInt32, count ) == false )
                    return DevCommandFailure::invalidArguments();
                uint32                                                   placementID = 0;
                const expected<HousingPlotComponent*, DevCommandFailure> plot        = readFurniture( listArgument, placementID );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                return makeUseResult( ( ( *plot )->*Transfer )( placementID, hashed_string( listArgument[2] ), count ) );
            }

            /** @brief `housing.craft <plot> <placementID> <recipe>` */
            static DevCommandResult runCraft( const vector<string>& listArgument )
            {
                uint32                                                   placementID = 0;
                const expected<HousingPlotComponent*, DevCommandFailure> plot        = readFurniture( listArgument, placementID );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                return makeUseResult( ( *plot )->craft( placementID, hashed_string( listArgument[2] ) ) );
            }

            /** @brief `housing.visit <plot> <resident> <activity> [giftItem]` */
            static DevCommandResult runVisit( const vector<string>& listArgument )
            {
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                const hashed_string gift = listArgument.size() > 3 ? hashed_string( listArgument[3] ) : hashed_string{};
                return makeUseResult( ( *plot )->visitResident( hashed_string( listArgument[1] ), hashed_string( listArgument[2] ), gift ) );
            }

            /** @brief `housing.save <plot> <file>` — 부지 상태를 절대 경로(시나리오의 `{out}/…`)에 쓴다. */
            static DevCommandResult runSave( const vector<string>& listArgument )
            {
                const expected<AbsolutePath, DevCommandFailure> readPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[1] );
                if ( readPath.has_value() == false )
                    return DevCommandFailure::make( readPath.error() );
                const AbsolutePath&                   path = *readPath;
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                HousingPlotComponent* const pPlot = *plot;
                if ( saveToFile( *pPlot, path ) == false )
                    return DevCommandFailure::make( "housing: save failed (see the log)" );
                return DevCommandReply::okFormat( "housing: saved %#", path.str() );
            }

            /** @brief `housing.load <plot> <file>` — 부지 상태를 바꾸고 뷰를 다시 세운다. */
            static DevCommandResult runLoad( const vector<string>& listArgument )
            {
                const expected<AbsolutePath, DevCommandFailure> readPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[1] );
                if ( readPath.has_value() == false )
                    return DevCommandFailure::make( readPath.error() );
                const AbsolutePath&                   path = *readPath;
                const expected<HousingPlotComponent*> plot = AutomationTarget::findStartedComponentInActiveScene<HousingPlotComponent>( listArgument[0] );
                if ( plot.has_value() == false )
                    return DevCommandFailure::make( plot.error() );
                HousingPlotComponent* const pPlot = *plot;
                if ( loadFromFile( *pPlot, path ) == false )
                    return DevCommandFailure::make( "housing: load failed (see the log)" );
                return DevCommandReply::okFormat( "housing: loaded %#", path.str() );
            }

            /**
             * @brief 감시 값 `Housing.Placement` 입니다. 배치 id `key` 의 "x(cm) z(cm) 층 요(도)" 입니다(스냅 결과). 없는 id 면 값이 없습니다.
             * @details 키를 받고 글을 조립해 Dev 파일에 남는다. 값 하나를 읽는 감시 값(`Housing.Funds` 등)은 컴포넌트의 `FUNCTION( Watch )` 다.
             */
            [[nodiscard]] static bool tryGetPlacement( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = query.findTargetComponent<HousingPlotComponent>( outValue );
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
                if ( FileUtil::writeFile( absolutePath, { archive.getData(), static_cast<size_t>( archive.getSize() ) }, FileUtil::WriteParams{ FileUtil::WriteParams::SyncMode::Durable } ).has_value() )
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
                if ( plot.getNetRole() == NetSessionRole::Client )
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
                if ( kHousingPlotDevCommandsField<GhostPlaceablePrefab>.read( plot ).empty() || kHousingPlotDevCommandsField<GhostBlockedPrefab>.read( plot ).empty() )
                    context.addError( "both ghost prefabs are required" );
                const AssetRef<HousingPartCatalog>& partCatalog = kHousingPlotDevCommandsField<PartCatalog>.read( plot );
                if ( partCatalog.empty() )
                {
                    context.addError( "no part catalog" );
                    return;
                }
                const shared_ptr<const HousingPartCatalog> pCatalog = partCatalog.load().snapshot();
                if ( pCatalog == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "part catalog '%#' cannot be loaded", partCatalog.path() );
                    context.addError( textBuilder.view() );
                    return;
                }
                // 스냅 지점 · 판: 카탈로그 읽기와 같은 검사다(읽기를 지난 카탈로그는 비어 있다 — 핫 리로드 전 편집 사본을 보는 길이 같다).
                if ( settings.isExpansionOrdered() == false )
                {
                    context.addError( "every expansion step must be larger than the one before it" );
                    return;
                }
                const int2 maxSize = settings.computeMaxSize();
                for ( const HousingPartDef& part : pCatalog->getParts() )
                {
                    (void)pCatalog->validatePart( part, context );
                    const bool bFits        = part._sizeX <= maxSize._x && part._sizeZ <= maxSize._y;
                    const bool bFitsRotated = part._sizeZ <= maxSize._x && part._sizeX <= maxSize._y;
                    if ( bFits == false && bFitsRotated == false )
                    {
                        StringBuilder<constant::buffer::kMax256> textBuilder;
                        textBuilder.appendFormat( "part '%#' (%#x%#) never fits this %#x%# plot", part._id.c_str(), part._sizeX, part._sizeZ, maxSize._x, maxSize._y );
                        context.addError( textBuilder.view() );
                    }
                }
                // 부지 경계: 같은 씬의 다른 부지와 겹치거나 같은 id 를 쓰면 세이브가 남의 부지에 들어간다.
                const GameObject& owner = plot.getOwner();
                if ( owner.getPrimarySceneComponent() == nullptr )
                {
                    context.addError( "the plot object needs a scene component - its position is the plot origin" );
                    return;
                }
                const GameObjectManager* pManager = owner.getManager();
                if ( pManager == nullptr )
                    return;
                const float32 cellSize = pCatalog->getRoot()._cellSize;
                const float3  origin   = plot.getPlotOrigin();
                for ( const HousingPlotComponent* pOther : pManager->getComponentRegistry().getAll<HousingPlotComponent>() )
                {
                    const GameObject& ownerObject   = pOther->getOwner();
                    const bool        bOtherHasRoot = ownerObject.getPrimarySceneComponent() != nullptr;
                    if ( pOther == &plot || bOtherHasRoot == false )
                        continue; // 루트가 없는 부지는 제 검증이 알린다
                    const HousingPlotDesc& otherSettings = pOther->getSettings();
                    if ( otherSettings._plotID == settings._plotID )
                    {
                        StringBuilder<constant::buffer::kMax256> textBuilder2;
                        textBuilder2.appendFormat( "plot id '%#' is also used by another plot in this scene", settings._plotID.c_str() );
                        context.addError( textBuilder2.view() );
                    }
                    const float3 otherOrigin  = pOther->getPlotOrigin();
                    const int2   otherMaxSize = otherSettings.computeMaxSize();
                    const bool   bSeparateX   = origin._x + static_cast<float32>( maxSize._x ) * cellSize <= otherOrigin._x + MathUtil::kCoarseEpsilon ||
                                                otherOrigin._x + static_cast<float32>( otherMaxSize._x ) * cellSize <= origin._x + MathUtil::kCoarseEpsilon;
                    const bool   bSeparateZ   = origin._z + static_cast<float32>( maxSize._y ) * cellSize <= otherOrigin._z + MathUtil::kCoarseEpsilon ||
                                                otherOrigin._z + static_cast<float32>( otherMaxSize._y ) * cellSize <= origin._z + MathUtil::kCoarseEpsilon;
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
    SW_DEV_COMMAND( HousingFill, "housing.fill", "housing.fill <plot> <part> <level> [count]", "Try a part at the centre of every cell of one level, up to count placements (bulk furniture load)", &HousingPlotComponentDevCommandsInternal::runFill );
    SW_DEV_COMMAND( HousingRemove, "housing.remove", "housing.remove <plot> <placementID>", "Remove a placement from a housing plot and refund it", &HousingPlotComponentDevCommandsInternal::runRemove );
    SW_DEV_COMMAND( HousingMove, "housing.move", "housing.move <plot> <placementID> <x> <z> <level> <yawDegrees> [free]", "Move a placement on a housing plot", &HousingPlotComponentDevCommandsInternal::runMove );
    SW_DEV_COMMAND( HousingUse, "housing.use", "housing.use <plot> <placementID>", "Use a piece of furniture: light on/off, sit/stand, rest in a bed, open storage or workbench", &HousingPlotComponentDevCommandsInternal::runUse );
    SW_DEV_COMMAND( HousingIdle, "housing.idle", "housing.idle <plot> <hours>", "Claim the idle reward of a housing plot as if that many hours had passed", &HousingPlotComponentDevCommandsInternal::runIdle );
    SW_DEV_COMMAND( HousingDeposit, "housing.deposit", "housing.deposit <plot> <placementID> <item> <count>", "Put bag items into a storage furniture",
                    &HousingPlotComponentDevCommandsInternal::runTransfer<&HousingPlotComponent::deposit> );
    SW_DEV_COMMAND( HousingWithdraw, "housing.withdraw", "housing.withdraw <plot> <placementID> <item> <count>", "Take items out of a storage furniture",
                    &HousingPlotComponentDevCommandsInternal::runTransfer<&HousingPlotComponent::withdraw> );
    SW_DEV_COMMAND( HousingCraft, "housing.craft", "housing.craft <plot> <placementID> <recipe>", "Craft a recipe at a workbench with the player's bag", &HousingPlotComponentDevCommandsInternal::runCraft );
    SW_DEV_COMMAND( HousingVisit, "housing.visit", "housing.visit <plot> <resident> <activity> [giftItem]", "Talk to or give a gift to a resident living on the plot", &HousingPlotComponentDevCommandsInternal::runVisit );
    SW_DEV_COMMAND( HousingGuest, "housing.guest", "housing.guest <plot> <guestNumber>", "Count a visit of a guest on a plot that is open to visitors", &HousingPlotComponentDevCommandsInternal::runGuest );
    SW_DEV_COMMAND( HousingSave, "housing.save", "housing.save <plot> <file>", "Write a housing plot's layout and funds to a file", &HousingPlotComponentDevCommandsInternal::runSave );
    SW_DEV_COMMAND( HousingLoad, "housing.load", "housing.load <plot> <file>", "Replace a housing plot's layout and funds from a file and rebuild its parts", &HousingPlotComponentDevCommandsInternal::runLoad );
    SW_AUTOMATION_QUERY_WATCH( housingPlacement, "Housing.Placement", "\"xCm zCm level yawDegrees\" of placement id key on the target housing plot", &HousingPlotComponentDevCommandsInternal::tryGetPlacement, true, true, Simulation );
    SW_STATIC_REGISTRATION( DataValidator, HousingPlot, "HousingPlotComponent", &TypeCastUtil::findStaticType<HousingPlotComponent>, nullptr,
                            &HousingPlotComponentDevCommandsInternal::validatePlot );

} // namespace sw

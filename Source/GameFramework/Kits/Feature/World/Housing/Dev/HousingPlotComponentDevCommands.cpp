/**
 * @file HousingPlotComponentDevCommands.cpp
 * @brief `HousingPlotComponent` 의 개발 명령입니다(감시 값은 HousingPlotComponentWatches.cpp, 맵 검사는 HousingPlotComponentValidation.cpp). `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Console/DevCommandRegistry.h"
#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/Subsystem/SceneNetLink.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Reflection/EnumName.h"
#include "Engine/Scene/SceneManager.h"
#include "Engine/Serialization/Serializer/Archive.h"

#include "GameFramework/Kits/Feature/World/Housing/Component/HousingNetSessionComponent.h"
#include "GameFramework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"
#include "GameFramework/Runtime/Foundation/Save/StatefulComponentRegistrar.h"
#include "GameFramework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
    namespace
    {
        struct HousingPlotComponentDevCommandsInternal
        {
            /** @brief 활성 씬에서 이름 @p objectName 의 열린 부지입니다. 없으면 nullptr 이고 부르는 쪽이 `makeNoPlotReply` 로 답한다. */
            static HousingPlotComponent* findPlot( const string& objectName )
            {
                GameObject*           pObject = engine::findActiveObject( hashed_string( objectName ) );
                HousingPlotComponent* pPlot   = pObject != nullptr ? pObject->getComponent<HousingPlotComponent>() : nullptr;
                return pPlot != nullptr && pPlot->isStarted() ? pPlot : nullptr;
            }

            /** @brief 그 이름의 열린 부지가 없을 때의 답입니다. */
            static string makeNoPlotReply( const string& objectName )
            {
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "no open housing plot named '%#' in the active scene", objectName );
                return string( reply.view() );
            }

            /** @brief `<x> <z> <level> <yawDegrees> [free]` 를 @p first 자리부터 읽습니다. 날 변환(부지 기준)과 모드입니다. */
            [[nodiscard]] static bool readTransform( const vector<string>& listArgument, size_t first, HousingTransform& outTransform, HousingPlacementMode& outMode )
            {
                if ( listArgument.size() != first + 4 && listArgument.size() != first + 5 )
                    return false;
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

            /** @brief 결과 한 줄입니다(개발 명령 답). */
            static string describe( const HousingPlotComponent& plot, HousingPlaceResult result )
            {
                StringBuilder<constant::buffer::kMax256> resultBuilder;
                resultBuilder.appendFormat( "%# placements %# funds %#", getEnumName( result ), plot.getLayout().getPlacements().size(), plot.getFunds() );
                return string( resultBuilder.view() );
            }

            /** @brief 배치 id 인자입니다(1 이상). */
            [[nodiscard]] static bool readPlacementID( const string& argument, uint32& outPlacementID )
            {
                int32 value = 0;
                if ( StringUtil::parseInt( argument, value ) == false || value <= 0 )
                    return false;
                outPlacementID = static_cast<uint32>( value );
                return true;
            }

            /** @brief `housing.preview <plot> <part> <x> <z> <level> <yawDegrees> [free]` — 고스트를 세우고 까닭을 답한다. */
            static bool runPreview( const vector<string>& listArgument, string& outReply )
            {
                HousingCandidate candidate;
                if ( listArgument.size() < 2 || readTransform( listArgument, 2, candidate._transform, candidate._mode ) == false )
                    return false;
                HousingPlotComponent* pPlot = findPlot( listArgument[0] );
                if ( pPlot == nullptr )
                {
                    outReply = makeNoPlotReply( listArgument[0] );
                    return true;
                }
                candidate._partID                              = hashed_string( listArgument[1] );
                const HousingPlaceCheck                  check = pPlot->previewPlacement( candidate );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "%# at %#,%# level %# cost %#", getEnumName( check._result ), check._transform._position._x, check._transform._position._y, check._transform._level, check._cost );
                outReply = string( replyBuilder.view() );
                return true;
            }

            /** @brief `housing.place <plot> <part> <x> <z> <level> <yawDegrees> [free]` */
            static bool runPlace( const vector<string>& listArgument, string& outReply )
            {
                HousingCandidate candidate;
                if ( listArgument.size() < 2 || readTransform( listArgument, 2, candidate._transform, candidate._mode ) == false )
                    return false;
                HousingPlotComponent* pPlot = findPlot( listArgument[0] );
                if ( pPlot == nullptr )
                {
                    outReply = makeNoPlotReply( listArgument[0] );
                    return true;
                }
                candidate._partID                               = hashed_string( listArgument[1] );
                uint32                                   newID  = 0;
                const HousingPlaceResult                 result = pPlot->place( candidate, newID );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "id %# - %#", newID, describe( *pPlot, result ) );
                outReply = string( replyBuilder.view() );
                return true;
            }

            /**
             * @brief `housing.fill <plot> <part> <level>` — 층 @p level 의 칸마다(가운데, 격자 · 요 0) 부품을 놓아 본다. 대량 가구 부하 시나리오의 입력이다.
             * @details 놓인 수와 마지막 결과를 답한다. 겹침 · 받침 · 값이 막은 칸은 건너뛴다(규칙은 `place` 그대로 — 우회하지 않는다).
             */
            static bool runFill( const vector<string>& listArgument, string& outReply )
            {
                int32 level = 0;
                if ( listArgument.size() != 3 || StringUtil::parseInt( listArgument[2], level ) == false || level < 0 )
                    return false;
                HousingPlotComponent* pPlot = findPlot( listArgument[0] );
                if ( pPlot == nullptr )
                {
                    outReply = makeNoPlotReply( listArgument[0] );
                    return true;
                }
                const HousingPlotSettings& settings = pPlot->getLayout().getSettings();
                const HousingPartCatalog&  catalog  = *pPlot->getLayout().getCatalog(); // 열린 부지는 카탈로그가 있다(findPlot 이 본다)
                const HousingPartDef*      pPart    = catalog.findPart( hashed_string( listArgument[1] ) );
                if ( pPart == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "housing: no part '%#' in the plot's catalog", listArgument[1] );
                    outReply = string( replyBuilder.view() );
                    return true;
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
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "filled %# - %#", placed, describe( *pPlot, result ) );
                outReply = string( replyBuilder.view() );
                return true;
            }

            /** @brief `housing.remove <plot> <placementID>` */
            static bool runRemove( const vector<string>& listArgument, string& outReply )
            {
                uint32 placementID = 0;
                if ( listArgument.size() != 2 || readPlacementID( listArgument[1], placementID ) == false )
                    return false;
                HousingPlotComponent* pPlot = findPlot( listArgument[0] );
                outReply                    = pPlot != nullptr ? string( describe( *pPlot, pPlot->remove( placementID ) ) ) : makeNoPlotReply( listArgument[0] );
                return true;
            }

            /** @brief `housing.move <plot> <placementID> <x> <z> <level> <yawDegrees> [free]` */
            static bool runMove( const vector<string>& listArgument, string& outReply )
            {
                uint32               placementID = 0;
                HousingTransform     transform;
                HousingPlacementMode mode = HousingPlacementMode::Grid;
                if ( listArgument.size() < 2 || readPlacementID( listArgument[1], placementID ) == false || readTransform( listArgument, 2, transform, mode ) == false )
                    return false;
                HousingPlotComponent* pPlot = findPlot( listArgument[0] );
                outReply                    = pPlot != nullptr ? string( describe( *pPlot, pPlot->move( placementID, transform, mode ) ) ) : makeNoPlotReply( listArgument[0] );
                return true;
            }

            /** @brief `housing.save <plot> <file>` — 부지 상태를 절대 경로(시나리오의 `{out}/…`)에 쓴다. */
            static bool runSave( const vector<string>& listArgument, string& outReply )
            {
                AbsolutePath path;
                if ( listArgument.size() != 2 || DevCommandRegistry::readDiskPathArgument( listArgument[1], path, outReply ) == false )
                    return false;
                HousingPlotComponent* pPlot = findPlot( listArgument[0] );
                if ( pPlot == nullptr )
                {
                    outReply = makeNoPlotReply( listArgument[0] );
                    return true;
                }
                if ( pPlot->saveToFile( path ) == false )
                {
                    outReply = "housing: save failed (see the log)";
                    return true;
                }
                StringBuilder<constant::buffer::kMax512> replyBuilder;
                replyBuilder.appendFormat( "housing: saved %#", path.str() );
                outReply = string( replyBuilder.view() );
                return true;
            }

            /** @brief `housing.load <plot> <file>` — 부지 상태를 바꾸고 뷰를 다시 세운다. */
            static bool runLoad( const vector<string>& listArgument, string& outReply )
            {
                AbsolutePath path;
                if ( listArgument.size() != 2 || DevCommandRegistry::readDiskPathArgument( listArgument[1], path, outReply ) == false )
                    return false;
                HousingPlotComponent* pPlot = findPlot( listArgument[0] );
                if ( pPlot == nullptr )
                {
                    outReply = makeNoPlotReply( listArgument[0] );
                    return true;
                }
                if ( pPlot->loadFromFile( path ) == false )
                {
                    outReply = "housing: load failed (see the log)";
                    return true;
                }
                StringBuilder<constant::buffer::kMax512> replyBuilder;
                replyBuilder.appendFormat( "housing: loaded %#", path.str() );
                outReply = string( replyBuilder.view() );
                return true;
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
} // namespace sw

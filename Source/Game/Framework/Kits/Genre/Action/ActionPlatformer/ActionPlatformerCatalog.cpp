#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionRogueRun.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct ActionPlatformerCatalogInternal
        {
            static constexpr utf8 kWallTile = '#'; ///< 조각을 다 붙인 방의 오른쪽 끝을 막는 글자

            /** @brief 줄마다의 @p bLast 이면 마지막, 아니면 첫 글자를 위에서부터 이은 이음 열입니다. 빈 줄은 이을 수 없으므로 빈 글로 답합니다. */
            static string makeSeam( const vector<ActionRoomRowDef>& listRow, bool bLast )
            {
                string seam;
                for ( const ActionRoomRowDef& row : listRow )
                {
                    if ( row._tiles.empty() || row._tiles.size() != listRow.front()._tiles.size() )
                        return string{};
                    seam += bLast ? row._tiles.back() : row._tiles.front();
                }
                return seam;
            }
        };
    } // namespace

    RunMapRules ActionRogueChapterDef::makeMapRules() const
    {
        return RunMapRules::make( _floorCount, _columnCount, _pathCount, _listNodeRule, _listForcedFloor );
    }

    const ActionMaskDef* ActionRogueDef::findMask( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&ActionMaskDef::_id>( _listMask, id );
    }

    string ActionRogueDef::makeProgressFileName() const
    {
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "rogue.%#.progress", _id.c_str() );
        return builder.toString();
    }

    bool ActionRogueDef::validateFacilityUpgrades( const RunUpgradeCatalog& upgrades ) const
    {
        bool bValid = true;
        for ( const ActionRogueFacilityDef& facility : _listFacility )
        {
            for ( const CatalogKey<RunUpgradeDef>& upgradeKey : facility._listUpgrade )
            {
                const RunUpgradeDef* const pUpgrade = upgrades.find( upgradeKey );
                if ( pUpgrade != nullptr && pUpgrade->_kind == RunUpgradeKind::Permanent )
                    continue;
                SW_LOG_ERROR_ID( "ActionPlatformer.FacilityUnknownUpgrade", "[ActionPlatformer] 판 '%#' 의 시설 '%#' 이 파는 '%#' 은 영구 강화가 아닙니다", _id.c_str(), facility._npcID.c_str(), upgradeKey.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }

    optional<int32> ActionCutsceneDef::findPanelIndex( float32 elapsed ) const
    {
        float32 end = 0.0f;
        for ( size_t index = 0; index < _listPanel.size(); ++index )
        {
            end += _listPanel[index]._time.toSecondsFloat32();
            if ( elapsed < end )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    const ActionCutscenePaletteColorDef* ActionCutsceneDef::findPaletteColor( utf8 key ) const
    {
        for ( const ActionCutscenePaletteColorDef& ink : _listInk )
        {
            if ( ink._key.empty() == false && ink._key[0] == key )
                return &ink;
        }
        return nullptr;
    }

    const ActionRoomDef* ActionPlatformerCatalog::findRoom( const hashed_string& kind, int32 variant ) const
    {
        vector<const ActionRoomDef*> listRoom;
        for ( const ActionRoomDef& room : _roomCatalog.getAll() )
        {
            if ( room._kind == kind )
                listRoom.push_back( &room );
        }
        return listRoom.empty() ? nullptr : listRoom[static_cast<size_t>( variant ) % listRoom.size()];
    }

    optional<ActionRoomDef> ActionPlatformerCatalog::makeRoom( const hashed_string& kind, int32 variant, uint32 seed ) const
    {
        const ActionRoomDef* pRoom = findRoom( kind, variant );
        if ( pRoom == nullptr )
            return nullopt;
        ActionRoomDef         room = *pRoom;
        DeterministicRandom32 random{ seed };
        if ( room._listFood.empty() == false )
        {
            const hashed_string foodID = room._listFood[static_cast<size_t>( random.nextInt( 0, static_cast<int32>( room._listFood.size() ) - 1 ) )];
            room._listFood.clear();
            room._listFood.push_back( foodID );
        }
        if ( room._piecePool.empty() )
            return room;
        vector<const ActionRoomPieceDef*> listPiece;
        for ( const ActionRoomPieceDef& piece : _roomPieceCatalog.getAll() )
        {
            if ( piece._pool == room._piecePool )
                listPiece.push_back( &piece );
        }
        random.shuffle( listPiece );
        for ( int32 index = 0; index < room._pieceCount; ++index )
        {
            const ActionRoomPieceDef& piece = *listPiece[static_cast<size_t>( index ) % listPiece.size()];
            const float32             left  = static_cast<float32>( room._listRow.front()._tiles.size() ); // 글자 하나가 1 m 칸이다
            for ( ActionRoomEnemyDef enemy : piece._listEnemy )
            {
                enemy._x += left;
                room._listEnemy.push_back( enemy );
            }
            for ( size_t row = 0; row < room._listRow.size(); ++row )
            {
                room._listRow[row]._tiles += piece._listRow[row]._tiles;
            }
        }
        for ( ActionRoomRowDef& row : room._listRow )
        {
            row._tiles += ActionPlatformerCatalogInternal::kWallTile;
        }
        return room;
    }

    bool ActionPlatformerCatalog::validateFoodUpgrades( const RunUpgradeCatalog& upgrades ) const
    {
        bool bValid = true;
        for ( const ActionFoodDef& food : _foodCatalog.getAll() )
        {
            if ( food._upgrade.empty() )
                continue;
            const RunUpgradeDef* const pUpgrade = upgrades.find( food._upgrade );
            if ( pUpgrade != nullptr && pUpgrade->_kind == RunUpgradeKind::Passive )
                continue;
            SW_LOG_ERROR_ID( "ActionPlatformer.FoodUnknownUpgrade", "[ActionPlatformer] 음식 '%#' 의 강화 '%#' 은 Passive 강화가 아닙니다", food._id.c_str(), food._upgrade.c_str() );
            bValid = false;
        }
        return bValid;
    }

    ActionPlatformerCatalog::ActionPlatformerCatalog()
        : _stageCatalog{}
        , _patternCatalog{}
        , _roomCatalog{}
        , _roomPieceCatalog{}
        , _foodCatalog{}
        , _spellCatalog{}
        , _cutsceneCatalog{}
        , _rogueCatalog{}
        , _grading{}
        , _actionMotorSettings{}
        , _hook{}
        , _defense{}
        , _motorSettings{}
        , _motorCount{ 0 }
    {
    }

    XMLElementReadResult ActionPlatformerCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<ActionPlatformerCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ActionPlatformerCatalog::loadStage>( "Stage" ),
            Element::of<&ActionPlatformerCatalog::loadPattern>( "Pattern" ),
            Element::of<&ActionPlatformerCatalog::loadGrading>( "Grading" ),
            Element::of<&ActionPlatformerCatalog::_actionMotorSettings>( "Body" ),
            Element::of<&ActionPlatformerCatalog::loadDefense>( "Defense" ),
            Element::of<&ActionPlatformerCatalog::loadMotor>( "Motor" ),
            Element::of<&ActionPlatformerCatalog::loadHook>( "Hook" ),
            Element::of<&ActionPlatformerCatalog::loadRoom>( "Room" ),
            Element::of<&ActionPlatformerCatalog::loadRoomPiece>( "RoomPiece" ),
            Element::of<&ActionPlatformerCatalog::loadFood>( "Food" ),
            Element::of<&ActionPlatformerCatalog::loadSpell>( "Spell" ),
            Element::of<&ActionPlatformerCatalog::loadCutscene>( "Cutscene" ),
            Element::of<&ActionPlatformerCatalog::loadRogue>( "Rogue" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        // 등급표는 점수를 등급으로 바꾸는 유일한 근거다 — 코드가 대신 정한 표를 쓰지 않는다.
        if ( _grading._listGrade.empty() )
        {
            context.addError( "ActionPlatformerCatalog.NeedsGradingLeastOne", "needs <Grading> with at least one <Grade id=\"..\" min=\"..\"/>" );
            return XMLElementReadResult::makeFailed();
        }
        // 몸의 움직임 규칙도 데이터에만 있다 — 게임이 C++ 기본값으로 몸을 열 길이 없다(감사 K-4).
        if ( _motorCount == 0 )
        {
            context.addError( "ActionPlatformerCatalog.MotorMissing", "needs one <Motor .../> line (every movement rule value is data)" );
            return XMLElementReadResult::makeFailed();
        }
        const bool bRogues = validateRogues( context );
        const bool bPieces = validateRoomPieces( context );
        if ( bRogues == false || bPieces == false )
            return XMLElementReadResult::makeFailed();
        return result;
    }

    bool ActionPlatformerCatalog::loadDefense( const XMLNode& node, ValidationContext& context )
    {
        DefenseRules defense;
        if ( defense.load( node, context ) == false )
            return false;
        _defense = std::move( defense ); // 덧씌우는 파일(합치기)은 규칙 전체를 바꾼다
        return true;
    }

    bool ActionPlatformerCatalog::loadHook( const XMLNode& node, ValidationContext& context )
    {
        auto [hook, bHookRead] = XMLFields::readProperties<ActionGrapplingHookDef>( node, context );
        if ( bHookRead == false )
            return false;
        _hook = hook;
        return true;
    }

    bool ActionPlatformerCatalog::loadRoom( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<ActionRoomDef> read   = XMLFields::readProperties<ActionRoomDef>( node, context );
        ActionRoomDef&                    room   = read._value;
        bool                              bValid = read._bValid;
        bValid                                   = GameDataXML::readChildrenInto( node, "Row", context, room._listRow ) && bValid;
        bValid                                   = GameDataXML::readChildrenInto( node, "Enemy", context, room._listEnemy ) && bValid;
        const bool bEnemies                      = room._listEnemy.empty() == false || room._piecePool.empty() == false; // 조각은 저마다 적을 가진다
        if ( room._listRow.empty() || bEnemies == false )
        {
            context.addError( "ActionPlatformerCatalog.RoomIncomplete", "<Room id=\"%#\"> needs <Row> and <Enemy>", room._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( room, context, _roomCatalog );
    }

    bool ActionPlatformerCatalog::loadRoomPiece( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<ActionRoomPieceDef> read   = XMLFields::readProperties<ActionRoomPieceDef>( node, context );
        ActionRoomPieceDef&                    piece  = read._value;
        bool                                   bValid = read._bValid;
        bValid                                        = GameDataXML::readChildrenInto( node, "Row", context, piece._listRow ) && bValid;
        bValid                                        = GameDataXML::readChildrenInto( node, "Enemy", context, piece._listEnemy ) && bValid;
        if ( piece._listRow.empty() || piece._listEnemy.empty() )
        {
            context.addError( "ActionPlatformerCatalog.RoomPieceIncomplete", "<RoomPiece id=\"%#\"> 에 <Row> 와 <Enemy> 가 있어야 합니다", piece._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( piece, context, _roomPieceCatalog );
    }

    bool ActionPlatformerCatalog::loadFood( const XMLNode& node, ValidationContext& context )
    {
        auto [food, bFoodRead] = XMLFields::readProperties<ActionFoodDef>( node, context );
        return bFoodRead && GameDataXML::addUnique( food, context, _foodCatalog );
    }

    bool ActionPlatformerCatalog::loadSpell( const XMLNode& node, ValidationContext& context )
    {
        auto [spell, bSpellRead] = XMLFields::readProperties<ActionSpellDef>( node, context );
        return bSpellRead && GameDataXML::addUnique( spell, context, _spellCatalog );
    }

    bool ActionPlatformerCatalog::loadCutscene( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<ActionCutsceneDef> read     = XMLFields::readProperties<ActionCutsceneDef>( node, context );
        ActionCutsceneDef&                    cutscene = read._value;
        bool                                  bValid   = read._bValid;
        bValid                                         = GameDataXML::readChildrenInto( node, "Ink", context, cutscene._listInk ) && bValid;
        for ( const XMLNode child : node.children() )
        {
            if ( child.isNamed( "Panel" ) == false )
                continue;
            PropertyReadResult<ActionCutscenePanelDef> panel = XMLFields::readProperties<ActionCutscenePanelDef>( child, context );
            bValid                                           = panel._bValid && GameDataXML::readChildrenInto( child, "Row", context, panel._value._listRow ) && bValid;
            cutscene._listPanel.push_back( std::move( panel._value ) );
        }
        if ( cutscene._listPanel.empty() )
        {
            context.addError( "ActionPlatformerCatalog.CutsceneEmpty", "<Cutscene id=\"%#\"> has no <Panel>", cutscene._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( cutscene, context, _cutsceneCatalog );
    }

    bool ActionPlatformerCatalog::loadRogue( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<ActionRogueDef> read   = XMLFields::readProperties<ActionRogueDef>( node, context );
        ActionRogueDef&                    rogue  = read._value;
        bool                               bValid = read._bValid;
        const bool                         bPools = rogue._listCombo.empty() == false && rogue._listSpell.empty() == false;
        // 가면을 쓰고 시작하는 판은 콤보 · 주문을 뽑지 않는다.
        if ( bPools == false && rogue._startMask.empty() )
        {
            context.addError( "ActionPlatformerCatalog.RogueIncomplete", "<Rogue id=\"%#\"> needs combos and spells, or a startMask", rogue._id.c_str() );
            bValid = false;
        }
        // 진행 파일 이름에 id 가 들어간다 — 대문자 · 긴 id 는 저장할 때가 아니라 읽을 때 알린다.
        string slotName{ LocalPlatformServices::kCloudSlotPrefix };
        slotName.append( rogue.makeProgressFileName() );
        if ( ILocalStore::isValidSlotName( slotName ) == false )
        {
            context.addError( "ActionPlatformerCatalog.RogueIDNotFileName", "<Rogue id=\"%#\"> 의 id 는 진행 파일 이름이 되므로 소문자 · 숫자 · '_' · '-' 로 짧게 적습니다", rogue._id.c_str() );
            bValid = false;
        }
        bValid                                   = loadChapters( node, context, rogue ) && bValid;
        bValid                                   = loadMasks( node, context, rogue ) && bValid;
        bValid                                   = GameDataXML::readChildrenInto( node, "Facility", context, rogue._listFacility ) && bValid;
        const ActionRogueFacilityDef* pDuplicate = VectorUtil::findDuplicateBy<&ActionRogueFacilityDef::_npcID>( rogue._listFacility );
        if ( pDuplicate != nullptr )
        {
            context.addError( "ActionPlatformerCatalog.FacilityDuplicate", "<Rogue id=\"%#\"> 에 NPC '%#' 의 시설이 둘 있습니다", rogue._id.c_str(), pDuplicate->_npcID.c_str() );
            bValid = false;
        }
        vector<CatalogKey<RunUpgradeDef>> listSold;
        for ( const ActionRogueFacilityDef& facility : rogue._listFacility )
        {
            listSold.insert( listSold.end(), facility._listUpgrade.begin(), facility._listUpgrade.end() );
            // 갈림길에 나올 수 없는 방을 적은 시설은 영영 열리지 않는다.
            const bool bOnMap = ContainerUtil::containsIf( rogue._listChapter, [&facility]( const ActionRogueChapterDef& chapter )
            { return chapter.makeMapRules().canAppear( facility._roomKind ); } );
            if ( bOnMap && facility._listUpgrade.empty() == false )
                continue;
            context.addError( "ActionPlatformerCatalog.FacilityUnreachable", "<Rogue id=\"%#\"> 의 시설 '%#' 은 갈림길에 있는 방 종류(room)와 강화(upgrades)가 있어야 합니다", rogue._id.c_str(), facility._npcID.c_str() );
            bValid = false;
        }
        // 강화 하나를 여는 NPC 는 하나다 — 둘이 팔면 누구를 구해야 열리는지 정해지지 않는다.
        const CatalogKey<RunUpgradeDef>* pSoldTwice = VectorUtil::findDuplicate( listSold );
        if ( pSoldTwice != nullptr )
        {
            context.addError( "ActionPlatformerCatalog.FacilityUpgradeDuplicate", "<Rogue id=\"%#\"> 의 시설들이 강화 '%#' 을 두 번 팝니다", rogue._id.c_str(), pSoldTwice->c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( rogue, context, _rogueCatalog );
    }

    bool ActionPlatformerCatalog::loadChapters( const XMLNode& node, ValidationContext& context, ActionRogueDef& inoutRogue )
    {
        bool bValid = GameDataXML::readChildrenInto( node, "Chapter", inoutRogue._listChapter, [&]( const XMLNode& chapterNode )
        {
            PropertyReadResult<ActionRogueChapterDef> read    = XMLFields::readProperties<ActionRogueChapterDef>( chapterNode, context );
            ActionRogueChapterDef&                    chapter = read._value;
            read._bValid                                      = GameDataXML::readChildrenInto( chapterNode, "Node", context, chapter._listNodeRule ) && read._bValid;
            read._bValid                                      = GameDataXML::readChildrenInto( chapterNode, "Floor", context, chapter._listForcedFloor ) && read._bValid;
            if ( read._bValid == false )
                return read; // 범위 밖 층 수로 지도를 긋지 않는다
            RunMapRules mapRules;
            mapRules._floorCount = chapter._floorCount;
            for ( const RunForcedFloorDef& forced : chapter._listForcedFloor )
            {
                if ( mapRules.forceFloor( forced ) )
                    continue;
                context.addError( "ActionPlatformerCatalog.RogueFloorOutside", "<Rogue id=\"%#\"> fixes floor %# outside its %# floors", inoutRogue._id.c_str(), forced._index, chapter._floorCount );
                read._bValid = false;
            }
            RunMap map;
            if ( read._bValid && map.generate( chapter.makeMapRules(), 1 ) == false )
            {
                context.addError( "ActionPlatformerCatalog.RogueChapterMap", "<Rogue id=\"%#\"> 의 <Chapter> 로 갈림길 지도를 그을 수 없습니다", inoutRogue._id.c_str() );
                read._bValid = false;
            }
            return read;
        } );
        if ( inoutRogue._listChapter.empty() )
        {
            context.addError( "ActionPlatformerCatalog.RogueNoChapter", "<Rogue id=\"%#\"> 에 <Chapter> 가 하나 이상 있어야 합니다", inoutRogue._id.c_str() );
            bValid = false;
        }
        return bValid;
    }

    bool ActionPlatformerCatalog::loadMasks( const XMLNode& node, ValidationContext& context, ActionRogueDef& inoutRogue )
    {
        bool                       bValid    = GameDataXML::readChildrenInto( node, "Mask", inoutRogue._listMask, [&context]( const XMLNode& maskNode )
        {
            PropertyReadResult<ActionMaskDef> read     = XMLFields::readProperties<ActionMaskDef>( maskNode, context );
            const XMLNode                     statNode = maskNode.findChild( "Stats" );
            if ( statNode )
                read._bValid = read._value._stats.readAttributes( statNode, context ) && read._bValid;
            // 판이 읽지 않는 이름은 말없이 0 이다 — 쓰는 판이 하나라 읽을 때 본다.
            read._bValid = read._value._stats.validateNames( ActionRogueStat::kArrName, read._value._id.c_str(), context ) && read._bValid;
            return read;
        } );
        const ActionMaskDef* const pRepeated = VectorUtil::findDuplicateBy<&ActionMaskDef::_id>( inoutRogue._listMask );
        if ( pRepeated != nullptr )
        {
            context.addError( "ActionPlatformerCatalog.MaskDuplicate", "<Rogue id=\"%#\"> 에 가면 '%#' 이 둘 있습니다", inoutRogue._id.c_str(), pRepeated->_id.c_str() );
            bValid = false;
        }
        // 바꿔 쓰기는 콤보 전환이다 — 콤보가 같은 두 가면은 서로 바꿀 수 없다(`ActionPlatformerCombatSimulation::switchCombo`).
        const ActionMaskDef* const pSharedCombo = VectorUtil::findDuplicateBy<&ActionMaskDef::_comboID>( inoutRogue._listMask );
        if ( pSharedCombo != nullptr )
        {
            context.addError( "ActionPlatformerCatalog.MaskComboShared", "<Rogue id=\"%#\"> 의 가면 둘이 콤보 '%#' 을 함께 씁니다", inoutRogue._id.c_str(), pSharedCombo->_comboID.c_str() );
            bValid = false;
        }
        // 갈림길에 나올 수 없는 방을 적으면 가면을 영영 얻지 못한다.
        for ( const hashed_string& roomKind : inoutRogue._listMaskRoom )
        {
            const bool bOnMap = ContainerUtil::containsIf( inoutRogue._listChapter, [&roomKind]( const ActionRogueChapterDef& chapter )
            { return chapter.makeMapRules().canAppear( roomKind ); } );
            if ( bOnMap && inoutRogue._listMask.empty() == false )
                continue;
            context.addError( "ActionPlatformerCatalog.MaskRoomUnreachable", "<Rogue id=\"%#\"> 의 maskRooms '%#' 은 갈림길에 있는 방 종류여야 하고 <Mask> 가 하나 이상 있어야 합니다", inoutRogue._id.c_str(), roomKind.c_str() );
            bValid = false;
        }
        return bValid;
    }

    bool ActionPlatformerCatalog::validateRogues( ValidationContext& context ) const
    {
        bool bValid = true;
        for ( const ActionRoomDef& room : _roomCatalog.getAll() )
        {
            const bool bMissing = room._cutscene.empty() == false && _cutsceneCatalog.find( room._cutscene ) == nullptr;
            if ( bMissing == false )
                continue;
            context.addError( "ActionPlatformerCatalog.RoomUnknownCutscene", "<Room id=\"%#\"> names cutscene '%#' that no <Cutscene> declares", room._id.c_str(), room._cutscene.c_str() );
            bValid = false;
        }
        for ( const ActionRogueDef& rogue : _rogueCatalog.getAll() )
        {
            vector<hashed_string> listMissing;
            for ( const hashed_string& spellID : rogue._listSpell )
            {
                if ( _spellCatalog.find( spellID ) == nullptr )
                    listMissing.push_back( spellID );
            }
            for ( const ActionRogueChapterDef& chapter : rogue._listChapter )
            {
                for ( const RunNodeRule& rule : chapter._listNodeRule )
                {
                    if ( findRoom( rule._kind, 0 ) == nullptr )
                        VectorUtil::addUnique( listMissing, rule._kind );
                }
                for ( const RunForcedFloorDef& forced : chapter._listForcedFloor )
                {
                    if ( findRoom( forced._kind, 0 ) == nullptr )
                        VectorUtil::addUnique( listMissing, forced._kind );
                }
            }
            for ( const hashed_string& missing : listMissing )
            {
                context.addError( "ActionPlatformerCatalog.RogueUnknownName", "<Rogue id=\"%#\"> names '%#' that no <Spell> or <Room> declares", rogue._id.c_str(), missing.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }

    bool ActionPlatformerCatalog::validateRoomPieces( ValidationContext& context ) const
    {
        bool bValid = true;
        for ( const ActionRoomDef& room : _roomCatalog.getAll() )
        {
            if ( room._piecePool.empty() )
                continue;
            const string seam       = ActionPlatformerCatalogInternal::makeSeam( room._listRow, true );
            bool         bPoolFound = false;
            for ( const ActionRoomPieceDef& piece : _roomPieceCatalog.getAll() )
            {
                if ( piece._pool != room._piecePool )
                    continue;
                bPoolFound        = true;
                const bool bLeft  = ActionPlatformerCatalogInternal::makeSeam( piece._listRow, false ) == seam;
                const bool bRight = ActionPlatformerCatalogInternal::makeSeam( piece._listRow, true ) == seam;
                const bool bFits  = bLeft && bRight;
                if ( bFits && seam.empty() == false )
                    continue;
                context.addError( "ActionPlatformerCatalog.RoomPieceSeam", "<RoomPiece id=\"%#\"> 의 줄 수나 양 끝 열이 <Room id=\"%#\"> 의 오른쪽 끝 열과 다릅니다", piece._id.c_str(), room._id.c_str() );
                bValid = false;
            }
            if ( bPoolFound && room._pieceCount > 0 )
                continue;
            context.addError( "ActionPlatformerCatalog.RoomPieceMissing", "<Room id=\"%#\"> 의 묶음 '%#' 에 <RoomPiece> 가 없거나 pieceCount 가 0 입니다", room._id.c_str(), room._piecePool.c_str() );
            bValid = false;
        }
        return bValid;
    }

    bool ActionPlatformerCatalog::loadMotor( const XMLNode& node, ValidationContext& context )
    {
        auto [motor, bMotorRead] = XMLFields::readProperties<PlatformerSettings>( node, context );
        if ( bMotorRead == false )
        {
            context.addError( "ActionPlatformerCatalog.MotorInvalid", "<Motor> has missing or out-of-range values" );
            return false;
        }
        _motorSettings = motor; // 덧씌우는 파일(합치기)은 규칙 전체를 바꾼다 — 칸 일부만 두지 않는다
        ++_motorCount;
        return true;
    }

    bool ActionPlatformerCatalog::loadGrading( const XMLNode& node, ValidationContext& context )
    {
        auto [grading, bValid] = XMLFields::readProperties<ActionGradingRules>( node, context );
        bValid                 = GameDataXML::readChildrenInto( node, "Grade", context, grading._listGrade ) && bValid;
        if ( grading._listGrade.empty() )
        {
            context.addError( "ActionPlatformerCatalog.GradingNeedsLeastOne", "<Grading> needs at least one <Grade>" );
            bValid = false;
        }
        if ( grading._timeWeight + grading._hitWeight + grading._collectWeight <= 0.0f )
        {
            context.addError( "ActionPlatformerCatalog.GradingWeightsTimeHits", "<Grading> weights (time, hits, collect) are all zero" );
            bValid = false;
        }
        if ( bValid == false )
            return false;
        _grading = grading;
        return true;
    }

    bool ActionPlatformerCatalog::loadStage( const XMLNode& node, ValidationContext& context )
    {
        auto [stage, bStageRead] = XMLFields::readProperties<ActionStageDef>( node, context );
        if ( bStageRead == false )
            return false;
        // 비밀이 겹치면 다 모아도 수집 점수가 만점이 못 되고, 체크포인트가 겹치면 뒤의 것을 영영 지나지 못한다.
        for ( const vector<hashed_string>* pList : { &stage._listCheckpoint, &stage._listSecret } )
        {
            const hashed_string* pDuplicate = VectorUtil::findDuplicate( *pList );
            if ( pDuplicate != nullptr )
            {
                context.addError( "ActionPlatformerCatalog.StageDuplicateName", "<Stage id=\"%#\"> lists '%#' twice", stage._id.c_str(), pDuplicate->c_str() );
                return false;
            }
        }
        // 부활 규칙은 스테이지마다 다르다(체크포인트 · 제자리 · 스폰 지점) — 적힌 `<Respawn>` 이 틀리면 그 스테이지를 넣지 않는다.
        const XMLNode respawnNode = node.findChild( "Respawn" );
        if ( respawnNode )
        {
            auto [respawn, bRespawnRead] = RespawnRules::readXML( respawnNode, context );
            if ( bRespawnRead == false )
                return false;
            stage._respawn = std::move( respawn );
        }
        return GameDataXML::addUnique( stage, context, _stageCatalog );
    }

    bool ActionPlatformerCatalog::loadPattern( const XMLNode& node, ValidationContext& context )
    {
        auto [pattern, bPatternRead] = AIPatternDef::readXML( node, context );
        return bPatternRead && GameDataXML::addUnique( pattern, context, _patternCatalog );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<ActionPlatformerCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( ActionPlatformerCatalog, ActionPlatformerCatalog, SW_KIT_API, ActionPlatformerCatalog::kAssetType.withLoader( AssetTypeLoader::of<ActionPlatformerCatalog>( MemoryTag::Game ) ) );
} // namespace sw

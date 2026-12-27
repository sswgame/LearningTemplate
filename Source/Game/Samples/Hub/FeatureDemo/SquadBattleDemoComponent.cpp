#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/SquadBattleDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/PlanarSkinComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

namespace sw
{
    namespace
    {
        struct SquadBattleDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDSQ" };
            static constexpr int32           kChoiceCount         = 3;
            static constexpr float32         kCoverHeight         = 0.55f; ///< 엄폐(뒷모습 웅크림) 때 모형 높이 배율
            static constexpr float32         kSpringStiffness     = 180.0f;
            static constexpr float32         kSpringDamping       = 12.0f;
            static constexpr float32         kShotKick            = 0.6f; ///< 발사 한 번의 반동 속도(m/s)
            static constexpr float32         kTouchKick           = 1.5f;
            static constexpr float32         kMillimetersPerMeter = 1000.0f;
            static constexpr int32           kNoPart              = -1; ///< 감시 값이 "없는 부위" 를 알리는 수
            static constexpr float32         kPercent             = 0.01f;

            /** @brief 던전 축복(`_boonPath`)이 주는 능력치의 이름입니다. */
            static constexpr utf8        kDamageBoon[] = "damage";
            static constexpr utf8        kCoverBoon[]  = "cover";
            static constexpr utf8        kBurstBoon[]  = "burst";
            static constexpr const utf8* kArrBoon[]    = { kDamageBoon, kCoverBoon, kBurstBoon };

            /** @brief 낀 장비가 주는 능력치의 이름입니다(백분율). 여러 게임이 함께 쓰는 아이템 표라 이름에 분대를 붙인다. */
            static constexpr utf8 kDamageGear[] = "squadDamage";
            static constexpr utf8 kCoverGear[]  = "squadCover";
            static constexpr utf8 kBurstGear[]  = "squadBurst";
        };
    } // namespace

    SquadBattleDemoComponent::SquadBattleDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
    {
    }

    SquadBattleDemoComponent::~SquadBattleDemoComponent() = default;

    bool SquadBattleDemoComponent::startGame()
    {
        if ( acquireRequired( _weaponPath, _pWeapons ) == false || acquireRequired( _projectilePath, _pProjectiles ) == false )
            return false;
        if ( acquireRequired( _elementPath, _pElements ) == false || acquireRequired( _boonPath, _pBoons ) == false )
            return false;
        if ( _pBoons->validateStatNames( SquadBattleDemoComponentInternal::kArrBoon ) == false )
            return false;

        _boonRandom.setSeed( _seed );
        _listBasePosition.clear();
        _listBaseScale.clear();
        for ( const GameObjectHandle handle : _listMemberObject )
        {
            const MeshComponent* const pMesh = findOn<MeshComponent>( handle );
            if ( pMesh == nullptr )
            {
                SW_LOG_ERROR_ID( "SquadBattleDemo.MemberModelMissing", "분대원 모형 오브젝트에 MeshComponent 가 없다" );
                return false;
            }
            _listBasePosition.push_back( pMesh->getLocalPosition() );
            _listBaseScale.push_back( pMesh->getLocalScale() );
        }
        const SkeletalMeshComponent* const pPortrait = findOn<SkeletalMeshComponent>( _portraitObject );
        if ( pPortrait == nullptr )
        {
            SW_LOG_ERROR_ID( "SquadBattleDemo.PortraitMissing", "일러스트 오브젝트에 SkeletalMeshComponent 가 없다" );
            return false;
        }
        _listBasePosition.push_back( pPortrait->getLocalPosition() );
        _listBaseScale.push_back( pPortrait->getLocalScale() );
        _listSpringOffset.assign( _listBasePosition.size(), 0.0f );
        _listSpringSpeed.assign( _listBasePosition.size(), 0.0f );
        _listLastAmmo.assign( _listMemberObject.size(), 0 );
        _bRunning = false; // 판은 Start 버튼이 연다(입장 횟수를 쓰지 않고 판이 열리는 길이 없다)
        return true;
    }

    void SquadBattleDemoComponent::updateGame( GameSeconds frameTime )
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        static const hashed_string s_modeButton{ CommonInputActions::kSquadMode };
        static const hashed_string s_startButton{ CommonInputActions::kSquadStart };
        static const hashed_string s_pick1Button{ CommonInputActions::kSquadPick1 };
        static const hashed_string s_pick2Button{ CommonInputActions::kSquadPick2 };
        static const hashed_string s_pick3Button{ CommonInputActions::kSquadPick3 };
        static const hashed_string s_touchButton{ CommonInputActions::kSquadTouch };
        static const hashed_string s_switchButton{ CommonInputActions::kSquadSwitch };
        static const hashed_string s_aimModeButton{ CommonInputActions::kSquadAimMode };
        static const hashed_string s_aimNextButton{ CommonInputActions::kSquadAimNext };
        static const hashed_string s_burstButton{ CommonInputActions::kSquadBurst };
        static const hashed_string s_reloadButton{ CommonInputActions::kSquadReload };
        static const hashed_string s_fireButton{ CommonInputActions::kSquadFire };

        if ( pPawn->wasNamedButtonTriggered( s_modeButton ) )
            changeMode();
        if ( pPawn->wasNamedButtonTriggered( s_startButton ) )
            startRound();
        if ( pPawn->wasNamedButtonTriggered( s_pick1Button ) )
            pick( 0 );
        if ( pPawn->wasNamedButtonTriggered( s_pick2Button ) )
            pick( 1 );
        if ( pPawn->wasNamedButtonTriggered( s_pick3Button ) )
            pick( 2 );
        if ( pPawn->wasNamedButtonTriggered( s_touchButton ) )
            touchPortrait();

        if ( _bRunning )
        {
            if ( pPawn->wasNamedButtonTriggered( s_switchButton ) )
                _battle.switchControlled();
            if ( pPawn->wasNamedButtonTriggered( s_aimModeButton ) )
                _battle.toggleAimMode();
            if ( pPawn->wasNamedButtonTriggered( s_aimNextButton ) )
                _battle.cycleAim( _setup );
            if ( pPawn->wasNamedButtonTriggered( s_burstButton ) )
                (void)_battle.burst( _setup ); // 맡은 분대원이 없으면 아무 일도 없다
            if ( pPawn->wasNamedButtonTriggered( s_reloadButton ) )
                _battle.reload();

            const bool bFire = pPawn->isButtonDown( PawnComponent::findOwnerButton( *this, s_fireButton ) );
            _battle.update( _setup, _pElements.get(), bFire, frameTime );
            _elapsed += frameTime.count();
            const bool bTimeOver = _mode == SquadMode::GuildBoss && _elapsed >= _guildTimeLimit.toSecondsFloat32();
            if ( _battle.getResult() != SquadResult::Ongoing || bTimeOver )
                finishRound();
        }
        updateViews( frameTime );
    }

    void SquadBattleDemoComponent::startRound()
    {
        if ( _bRunning || _listChoice.empty() == false ) // 축복을 고르기 전에는 다음 방이 없다
            return;
        if ( _mode == SquadMode::GuildBoss )
        {
            // 상용 서비스처럼 벽시계의 하루 경계(`_resetHour`)에서 입장 횟수가 다시 찬다
            _guild.advanceDay( _guildRules, PeriodicProgress::computeDay( DeterministicRunUtil::nowUnixMilliseconds().toSeconds(), _guildRules._resetHour ) );
            if ( _guild.trySpend( _guildRules, _guildAllowance, 1 ) == false )
                return;
        }

        SquadModifiers modifiers{};
        if ( _mode == SquadMode::Tower )
        {
            if ( _bCleared )
                ++_floor;
            if ( _listTowerScale.empty() == false )
                modifiers._bossHPScale = _listTowerScale[static_cast<size_t>( MathUtil::min( _floor, static_cast<int32>( _listTowerScale.size() ) ) - 1 )];
        }
        else if ( _mode == SquadMode::Dungeon )
        {
            if ( _bCleared )
                ++_room;
            StatBlock stats;
            _build.computeStats( *_pBoons, stats );
            modifiers._damageScale        = 1.0f + stats.getValue( hashed_string( SquadBattleDemoComponentInternal::kDamageBoon ) );
            modifiers._coverScale         = 1.0f + stats.getValue( hashed_string( SquadBattleDemoComponentInternal::kCoverBoon ) );
            modifiers._burstDurationScale = 1.0f + stats.getValue( hashed_string( SquadBattleDemoComponentInternal::kBurstBoon ) );
        }
        else if ( _mode == SquadMode::GuildBoss )
        {
            modifiers._bossHPScale = _guildBossScale;
        }
        applyGear( modifiers );

        _bCleared = false;
        _elapsed  = 0.0f;
        _bRunning = _battle.start( _setup, *_pWeapons, *_pProjectiles, modifiers, _seed );
        if ( _bRunning == false )
        {
            SW_LOG_ERROR_ID( "SquadBattleDemo.StartFailed", "분대전을 열지 못했다. 분대 · 부위 · 무기 표를 확인한다" );
            return;
        }
        for ( size_t member = 0; member < _listLastAmmo.size(); ++member )
        {
            const SquadMemberState* const pState = _battle.findMember( static_cast<int32>( member ) );
            _listLastAmmo[member]                = pState != nullptr ? pState->_weapon.getMagazineAmmo() : 0;
        }
    }

    void SquadBattleDemoComponent::applyGear( SquadModifiers& inoutModifiers )
    {
        const CharacterEquipmentComponent* const pGear = getOwner().getComponent<CharacterEquipmentComponent>();
        if ( pGear == nullptr )
            return;
        const auto percent = [pGear]( const utf8* pStat )
        { return pGear->computeEquippedStat( hashed_string( pStat ) ); };
        const float32 damage = percent( SquadBattleDemoComponentInternal::kDamageGear );
        inoutModifiers._damageScale *= 1.0f + damage * SquadBattleDemoComponentInternal::kPercent;
        inoutModifiers._coverScale *= 1.0f + percent( SquadBattleDemoComponentInternal::kCoverGear ) * SquadBattleDemoComponentInternal::kPercent;
        inoutModifiers._burstDurationScale *= 1.0f + percent( SquadBattleDemoComponentInternal::kBurstGear ) * SquadBattleDemoComponentInternal::kPercent;
        _gearDamagePercent = static_cast<int32>( damage );
    }

    void SquadBattleDemoComponent::finishRound()
    {
        _bRunning       = false;
        const bool bWin = _battle.getResult() == SquadResult::Win;
        _bCleared       = bWin;
        if ( _mode == SquadMode::Tower && bWin )
        {
            _highestFloor = MathUtil::max( _highestFloor, _floor );
        }
        else if ( _mode == SquadMode::Dungeon && bWin )
        {
            _build.roll( *_pBoons, RunBuild::makeMask( RunUpgradeKind::Boon ), SquadBattleDemoComponentInternal::kChoiceCount, _boonRandom, _listChoice );
        }
        else if ( _mode == SquadMode::Dungeon )
        {
            _build.clear();
            _boonCount = 0;
            _room      = 1;
        }
        else if ( _mode == SquadMode::GuildBoss )
        {
            _guildBest = MathUtil::max( _guildBest, _battle.getTotalDamage() );
        }
    }

    void SquadBattleDemoComponent::changeMode()
    {
        _mode     = _mode == SquadMode::GuildBoss ? SquadMode::Boss : static_cast<SquadMode>( static_cast<uint8>( _mode ) + 1 );
        _bRunning = false;
        _bCleared = false;
        _listChoice.clear();
    }

    void SquadBattleDemoComponent::pick( int32 index )
    {
        if ( _listChoice.empty() == false )
        {
            if ( index < static_cast<int32>( _listChoice.size() ) && _build.take( *_pBoons, _listChoice[static_cast<size_t>( index )] ) )
            {
                ++_boonCount;
                _listChoice.clear();
            }
            return;
        }
        DialogueRunnerComponent* const pRunner = findOn<DialogueRunnerComponent>( _portraitObject );
        if ( pRunner != nullptr )
            (void)pRunner->selectChoice( index ); // 선택을 기다리는 때만 듣는다
    }

    void SquadBattleDemoComponent::touchPortrait()
    {
        DialogueRunnerComponent* const pRunner = findOn<DialogueRunnerComponent>( _portraitObject );
        if ( pRunner == nullptr || pRunner->getState() == DialogueRunnerState::WaitingForChoice )
            return;
        if ( _listSpringSpeed.empty() == false )
            _listSpringSpeed.back() += SquadBattleDemoComponentInternal::kTouchKick;
        PlanarSkinComponent* const pSkin = findOn<PlanarSkinComponent>( _portraitObject );
        if ( pSkin != nullptr )
            pSkin->playReaction();
        if ( pRunner->getState() == DialogueRunnerState::ShowingDialogue )
        {
            (void)pRunner->advance();
            return;
        }
        pRunner->setListener( getOwner().getHandle() );
        if ( pRunner->startDialogue() )
            ++_touches;
    }

    void SquadBattleDemoComponent::updateViews( GameSeconds frameTime )
    {
        const float32 step = frameTime.count();
        for ( size_t index = 0; index < _listSpringOffset.size(); ++index )
        {
            float32& speed  = _listSpringSpeed[index];
            float32& offset = _listSpringOffset[index];
            speed += ( -SquadBattleDemoComponentInternal::kSpringStiffness * offset - SquadBattleDemoComponentInternal::kSpringDamping * speed ) * step;
            offset += speed * step;
        }
        for ( size_t member = 0; member < _listMemberObject.size(); ++member )
        {
            MeshComponent* const          pMesh  = findOn<MeshComponent>( _listMemberObject[member] );
            const SquadMemberState* const pState = _battle.findMember( static_cast<int32>( member ) );
            if ( pMesh == nullptr || pState == nullptr )
                continue;
            const int32 ammo = pState->_weapon.getMagazineAmmo();
            if ( ammo < _listLastAmmo[member] )
                _listSpringSpeed[member] += SquadBattleDemoComponentInternal::kShotKick;
            _listLastAmmo[member] = ammo;

            const float32 height = pState->_cover._bFiring ? 1.0f : SquadBattleDemoComponentInternal::kCoverHeight;
            float3        scale  = _listBaseScale[member];
            scale._y *= height;
            float3 position = _listBasePosition[member];
            position._x += _listSpringOffset[member];
            position._y *= height;
            pMesh->setLocalScale( scale );
            pMesh->setLocalPosition( position );
        }
        SkeletalMeshComponent* const pPortrait = findOn<SkeletalMeshComponent>( _portraitObject );
        if ( pPortrait != nullptr && _listBasePosition.empty() == false )
        {
            float3 position = _listBasePosition.back();
            position._x += _listSpringOffset.back();
            pPortrait->setLocalPosition( position );
        }
    }

    int32 SquadBattleDemoComponent::getPartHP( const hashed_string& partID ) const
    {
        for ( size_t part = 0; part < _setup._listPart.size(); ++part )
        {
            if ( _setup._listPart[part]._id == partID )
                return _battle.getPartHP( static_cast<int32>( part ) );
        }
        return SquadBattleDemoComponentInternal::kNoPart;
    }

    int32 SquadBattleDemoComponent::getAimedPart() const
    {
        const optional<int32> part = _battle.findAimedPart( _setup );
        return part.has_value() ? *part : SquadBattleDemoComponentInternal::kNoPart;
    }

    int32 SquadBattleDemoComponent::getAmmo() const
    {
        const SquadMemberState* const pState = _battle.findMember( _battle.getControlled() );
        return pState != nullptr ? pState->_weapon.getMagazineAmmo() : 0;
    }

    int32 SquadBattleDemoComponent::getPosture() const
    {
        const SquadMemberState* const pState = _battle.findMember( _battle.getControlled() );
        return pState != nullptr && pState->_cover._bFiring ? 1 : 0;
    }

    int32 SquadBattleDemoComponent::getSway() const
    {
        float32 largest = 0.0f;
        for ( const float32 offset : _listSpringOffset )
        {
            largest = MathUtil::max( largest, MathUtil::abs( offset ) );
        }
        return MathUtil::roundToIntClamped<int32>( largest * SquadBattleDemoComponentInternal::kMillimetersPerMeter );
    }

    int32 SquadBattleDemoComponent::getGuildTries() const
    {
        return _guild.getRemaining( _guildRules, _guildAllowance );
    }

    int32 SquadBattleDemoComponent::getGuildRank() const
    {
        if ( _guildBest <= 0 )
            return 0;
        int32 rank = 1;
        for ( const int32 damage : _listGuildDamage )
        {
            if ( damage > _guildBest )
                ++rank;
        }
        return rank;
    }

    void SquadBattleDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( SquadBattleDemoComponentInternal::kStateFormat ); // 진행은 상태 칸이라 `reflectedAs` 가 싣는다
    }
} // namespace sw

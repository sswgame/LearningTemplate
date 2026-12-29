#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/SquadBattleDemoComponent.h"

#include "Core/Base/Constants.h"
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
#include "Game/Samples/Hub/FeatureDemo/SquadGuildJudge.h"
#include "Game/Samples/Hub/FeatureDemo/SquadGuildNetSessionComponent.h"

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
        if ( loadRequired( _weaponPath, _pWeapons ) == false || loadRequired( _projectilePath, _pProjectiles ) == false )
            return false;
        if ( loadRequired( _elementPath, _pElements ) == false || loadRequired( _boonPath, _pBoons ) == false )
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
        _trial.stop(); // 판은 Start 버튼이 연다(입장 횟수를 쓰지 않고 판이 열리는 길이 없다)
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
        static const hashed_string s_fireButton{ CommonInputActions::kSquadFire };
        static const hashed_string s_switchButton{ CommonInputActions::kSquadSwitch };
        static const hashed_string s_aimModeButton{ CommonInputActions::kSquadAimMode };
        static const hashed_string s_aimNextButton{ CommonInputActions::kSquadAimNext };
        static const hashed_string s_burstButton{ CommonInputActions::kSquadBurst };
        static const hashed_string s_reloadButton{ CommonInputActions::kSquadReload };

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

        if ( _trial.isRunning() )
        {
            const auto addTriggered = [this, pPawn]( const hashed_string& name, SquadButton button )
            {
                if ( pPawn->wasNamedButtonTriggered( name ) )
                    _pendingButtonMask |= SquadInputRun::makeMask( button );
            };
            addTriggered( s_switchButton, SquadButton::Switch );
            addTriggered( s_aimModeButton, SquadButton::AimMode );
            addTriggered( s_aimNextButton, SquadButton::AimNext );
            addTriggered( s_burstButton, SquadButton::Burst );
            addTriggered( s_reloadButton, SquadButton::Reload );
            const uint32                         heldMask  = pPawn->isNamedButtonDown( s_fireButton ) ? SquadInputRun::makeMask( SquadButton::Fire ) : 0;
            SquadGuildNetSessionComponent* const pGuildNet = _mode == SquadMode::GuildBoss ? findGuildSession() : nullptr;
            const int32                          stepCount = _stepTimer.consume( frameTime ).getCount();
            for ( int32 step = 0; step < stepCount && _trial.isRunning(); ++step )
            {
                const uint32 buttonMask = heldMask | _pendingButtonMask;
                _pendingButtonMask      = 0;
                _trial.step( _setup, _pElements.get(), buttonMask );
                if ( pGuildNet != nullptr )
                    pGuildNet->recordStep( buttonMask );
            }
            if ( _trial.isRunning() == false )
                finishRound();
        }
        updateViews( frameTime );
    }

    void SquadBattleDemoComponent::startRound()
    {
        if ( _trial.isRunning() || _listChoice.empty() == false ) // 축복을 고르기 전에는 다음 방이 없다
            return;
        SquadGuildNetSessionComponent* const pGuildNet = _mode == SquadMode::GuildBoss ? findGuildSession() : nullptr;
        if ( pGuildNet != nullptr && pGuildNet->isReplica() )
        {
            pGuildNet->submitStart(); // 남은 횟수는 서버가 본다. 받아들이면 `startAcceptedGuildRound` 가 판을 연다
            return;
        }
        if ( _mode == SquadMode::GuildBoss )
        {
            _guild.advanceDay( _guildRules, computeGuildDay() );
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
        if ( pGuildNet == nullptr )
            applyGear( modifiers ); // 여럿이 겨루는 판은 서버가 아는 배율만 쓴다(`findGuildRules`)
        startTrial( modifiers, _mode == SquadMode::GuildBoss ? _guildTimeLimit : Duration::zero() );
    }

    void SquadBattleDemoComponent::startTrial( const SquadModifiers& modifiers, Duration timeLimit )
    {
        _bCleared          = false;
        _pendingButtonMask = 0;
        _stepTimer.reset();
        if ( _trial.start( _setup, *_pWeapons, *_pProjectiles, modifiers, _seed, timeLimit ) == false )
        {
            SW_LOG_ERROR_ID( "SquadBattleDemo.StartFailed", "분대전을 열지 못했다. 분대 · 부위 · 무기 표를 확인한다" );
            return;
        }
        for ( size_t member = 0; member < _listLastAmmo.size(); ++member )
        {
            const SquadMemberState* const pState = _trial.getBattle().findMember( static_cast<int32>( member ) );
            _listLastAmmo[member]                = pState != nullptr ? pState->_weapon.getMagazineAmmo() : 0;
        }
    }

    optional<SquadGuildRules> SquadBattleDemoComponent::findGuildRules() const
    {
        if ( isStarted() == false )
            return nullopt;
        SquadGuildRules rules;
        rules._pSetup                 = &_setup;
        rules._pWeapons               = _pWeapons.get();
        rules._pProjectiles           = _pProjectiles.get();
        rules._pElements              = _pElements.get();
        rules._pProgressRules         = &_guildRules;
        rules._allowanceID            = _guildAllowance;
        rules._modifiers._bossHPScale = _guildBossScale;
        rules._timeLimit              = _guildTimeLimit;
        rules._seed                   = _seed;
        return rules;
    }

    int64 SquadBattleDemoComponent::computeGuildDay() const
    {
        return PeriodicProgress::computeDay( DeterministicRunUtil::nowUnixMilliseconds().toSeconds(), _guildRules._resetHour );
    }

    void SquadBattleDemoComponent::startAcceptedGuildRound()
    {
        const optional<SquadGuildRules> rules = findGuildRules();
        if ( rules.has_value() && _mode == SquadMode::GuildBoss )
            startTrial( rules->_modifiers, rules->_timeLimit );
    }

    SquadGuildNetSessionComponent* SquadBattleDemoComponent::findGuildSession() const
    {
        SquadGuildNetSessionComponent* const pSession = getOwner().getComponent<SquadGuildNetSessionComponent>();
        return pSession != nullptr && pSession->isStarted() ? pSession : nullptr;
    }

    void SquadBattleDemoComponent::applyGear( SquadModifiers& inoutModifiers )
    {
        const CharacterEquipmentComponent* const pGear = getOwner().getComponent<CharacterEquipmentComponent>();
        if ( pGear == nullptr )
            return;
        const auto percent = [pGear]( const utf8* pStat )
        { return pGear->computeEquippedStat( hashed_string( pStat ) ); };
        const float32 damage = percent( SquadBattleDemoComponentInternal::kDamageGear );
        inoutModifiers._damageScale *= 1.0f + damage / constant::ratio::kPercent<float32>;
        inoutModifiers._coverScale *= 1.0f + percent( SquadBattleDemoComponentInternal::kCoverGear ) / constant::ratio::kPercent<float32>;
        inoutModifiers._burstDurationScale *= 1.0f + percent( SquadBattleDemoComponentInternal::kBurstGear ) / constant::ratio::kPercent<float32>;
        _gearDamagePercent = static_cast<int32>( damage );
    }

    void SquadBattleDemoComponent::finishRound()
    {
        const bool bWin = _trial.getBattle().getResult() == MatchResult::Win;
        _bCleared       = bWin;
        if ( _mode == SquadMode::Tower && bWin )
        {
            _highestFloor = MathUtil::max( _highestFloor, _floor );
        }
        else if ( _mode == SquadMode::Dungeon && bWin )
        {
            _build.roll( *_pBoons, RunBuild::makeMask( RunUpgradeType::Boon ), SquadBattleDemoComponentInternal::kChoiceCount, _boonRandom, _listChoice );
        }
        else if ( _mode == SquadMode::Dungeon )
        {
            _build.clear();
            _boonCount = 0;
            _room      = 1;
        }
        else if ( _mode == SquadMode::GuildBoss )
        {
            SquadGuildNetSessionComponent* const pGuildNet = findGuildSession();
            if ( pGuildNet != nullptr )
                pGuildNet->finishRound( getDamage() );
            else
                _guildBest = MathUtil::max( _guildBest, getDamage() );
        }
    }

    void SquadBattleDemoComponent::changeMode()
    {
        _mode     = _mode == SquadMode::GuildBoss ? SquadMode::Boss : static_cast<SquadMode>( static_cast<uint8>( _mode ) + 1 );
        _bCleared = false;
        _trial.stop();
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
            const SquadMemberState* const pState = _trial.getBattle().findMember( static_cast<int32>( member ) );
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
                return _trial.getBattle().getPartHP( static_cast<int32>( part ) );
        }
        return SquadBattleDemoComponentInternal::kNoPart;
    }

    int32 SquadBattleDemoComponent::getAimedPart() const
    {
        const optional<int32> part = _trial.getBattle().findAimedPart( _setup );
        return part.has_value() ? *part : SquadBattleDemoComponentInternal::kNoPart;
    }

    int32 SquadBattleDemoComponent::getAmmo() const
    {
        const SquadMemberState* const pState = _trial.getBattle().findMember( getControlled() );
        return pState != nullptr ? pState->_weapon.getMagazineAmmo() : 0;
    }

    int32 SquadBattleDemoComponent::getPosture() const
    {
        const SquadMemberState* const pState = _trial.getBattle().findMember( getControlled() );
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
        const SquadGuildNetSessionComponent* const pGuildNet = findGuildSession();
        return pGuildNet != nullptr && pGuildNet->isReplica() ? pGuildNet->getTryCount() : _guild.getRemaining( _guildRules, _guildAllowance );
    }

    int32 SquadBattleDemoComponent::getGuildBest() const
    {
        const SquadGuildNetSessionComponent* const pGuildNet = findGuildSession();
        return pGuildNet != nullptr ? pGuildNet->getBestDamage() : _guildBest;
    }

    int32 SquadBattleDemoComponent::getGuildRank() const
    {
        const SquadGuildNetSessionComponent* const pGuildNet = findGuildSession();
        if ( pGuildNet != nullptr )
            return pGuildNet->getRank();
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

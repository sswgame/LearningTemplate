#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/ISubtitleSink.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"

#include <cmath>
#include <utility>

namespace sw
{
    namespace
    {
        SW_COMPONENT_STATE_CODEC( DialogueRunnerComponent )

        struct DialogueRunnerComponentInternal
        {
            static constexpr int32    kDieSides                = 20;
            static constexpr float32  kNarrationCharsPerSecond = 30.0f; ///< 화자 없는 줄(해설)의 타자 속도
            static constexpr uint32   kCharsPerTypeSound       = 2;
            static constexpr uint32   kCheckSalt               = 0x0D1CE5u;
            static constexpr float32  kPerceiveSpeed           = 0.25f;                        ///< 집중 중 타자 속도 배율
            static constexpr Duration kShoutTime               = Duration::fromSeconds( 1.2 ); ///< 외침 · 집중선이 남는 시간
            static constexpr float32  kTurnDegrees             = 360.0f;

            /** @brief @p pSpeaker 의 타자 속도(글자/초)입니다. 화자가 없으면 해설 속도입니다. */
            static float32 getCharsPerSecond( const DialogueSpeaker* pSpeaker ) { return pSpeaker != nullptr ? pSpeaker->_charsPerSecond : kNarrationCharsPerSecond; }

            /** @brief 각도를 [-180, 180] 으로 접습니다. */
            static float32 wrapDegrees( float32 degrees ) { return std::remainder( degrees, kTurnDegrees ); }
        };
    } // namespace

    DialogueRunnerComponent::DialogueRunnerComponent( GameObject& owner )
        : Component{ owner }
        , _bPostSubtitles{ SW_FALSE }
        , _graph{}
        , _listCompiled{}
        , _pFlags{ nullptr }
        , _world{}
        , _pSubtitleSinkOverride{ nullptr }
        , _currentSpeaker{}
        , _currentText{}
        , _listCurrentChoice{}
        , _onLine{}
        , _onChoices{}
        , _onEvent{}
        , _onFinished{}
        , _restore{}
        , _currentSpeakerID{ kDialogueNoSpeaker }
        , _voiceObject{}
        , _expressionObject{}
        , _expressionName{}
        , _postedSubtitleID{ 0 }
    {
        setCanEverTick( true ); // 타자 출력 · 제한 시간. 기다리는 줄이 없으면 `onTick` 이 바로 돌아온다
    }

    void DialogueRunnerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _checkRandom.setSeed( DeterministicRandom32::deriveSeed( WorldSeed::makeForWorld( *this, _checkSeed ).getValue(), DialogueRunnerComponentInternal::kCheckSalt ) );
        if ( _graph._listNode.empty() )
            loadGraphFromPath();
        (void)_restore.open( *this );
        _usedSubscription = InteractableComponent::registerCompleted<&DialogueRunnerComponent::handleUsed>( *this ); // 상호작용이 없는 러너는 코드 · 콘솔이 연다
    }

    void DialogueRunnerComponent::handleUsed( const GameObject& user )
    {
        (void)startDialogueWith( user.getHandle() ); // 그래프가 비었으면 startDialogue 가 경고한다
    }

    bool DialogueRunnerComponent::startDialogueWith( const GameObjectHandle& listener, uint32 startNodeID )
    {
        if ( isWaiting() )
            return false;
        setListener( listener );
        return startDialogue( startNodeID );
    }

    void DialogueRunnerComponent::serializeState( StateIO& io )
    {
        if ( _restore.writeBeforeOpen( io ) )
            return;
        io.reflected( *this );
        if ( io.isWriting() )
            return;
        io.end();
        const DialogueAssetNode* pNode = isWaiting() && io.isOk() ? _graph.findNode( _currentNodeID ) : nullptr;
        // 기다리던 노드가 그래프에서 사라졌거나 종류가 바뀌었으면 이어 갈 수 없다(거절하면 OR_REVERT 가 앞 상태로 되돌린다).
        const bool bChoiceState = _state == DialogueRunnerState::WaitingForChoice;
        const bool bLineNode    = pNode != nullptr && ( pNode->_type == DialogueAssetNodeType::Dialogue || pNode->_type == DialogueAssetNodeType::Statement );
        const bool bNodeMatches = bChoiceState ? pNode != nullptr && pNode->_type == DialogueAssetNodeType::Choice : bLineNode;
        const bool bNodeUsable  = isWaiting() == false || bNodeMatches;
        if ( io.validate( bNodeUsable ) == false || io.validate( _record.isConsistent() ) == false )
            return;
        removePostedSubtitle();
        playVoice( nullptr ); // 되돌리기 전 줄의 음성 · 표정은 남기지 않는다. 음성은 다시 내지 않고 표정은 `showNode` 가 건다
        holdExpression( nullptr );
        _currentSpeakerID = kDialogueNoSpeaker;
        _currentSpeaker.clear();
        _currentText.clear();
        _listCurrentChoice.clear();
        if ( pNode != nullptr )
        {
            showNode( *pNode );
            revealAll(); // 되돌린 줄은 다시 타자 치지 않는다
        }
    }

    void DialogueRunnerComponent::onPostLoad()
    {
        Component::onPostLoad();
        loadGraphFromPath();
    }

    void DialogueRunnerComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( DialogueRunnerComponent, _graphPath ) )
            loadGraphFromPath();
    }

    void DialogueRunnerComponent::loadGraphFromPath()
    {
        if ( _graphPath.empty() )
            return;
        const string path = _graphPath.path();
        if ( loadGraphFile( AssetID{ path } ) == false )
            SW_LOG_WARNING_ID( "DialogueRunnerComponent.DialogueGraphCouldNot", "Dialogue graph '%#' could not be loaded", path );
    }

    void DialogueRunnerComponent::onEndPlay()
    {
        stopDialogue();
        Component::onEndPlay();
    }

    bool DialogueRunnerComponent::loadGraphFile( const AssetID& assetID )
    {
        const string_view xmlPath = assetID.view();
        _graphPath                = string( xmlPath );
        // 공유 캐시에서 받는다 — 씬 · 셀의 미리 읽기가 그래프를 붙들어 두므로 플레이 중 스폰이 파일을 읽지 않는다. 틀린 그래프를 비우는 쪽(`compileGraph`)이라 사본을 든다.
        const shared_ptr<const DialogueGraphAsset> pShared = SharedAssetCache<DialogueGraphAsset>::load( xmlPath ).snapshot();
        _graph                                             = pShared != nullptr ? *pShared : DialogueGraphAsset{};
        return pShared != nullptr && compileGraph();
    }

    void DialogueRunnerComponent::setGraph( DialogueGraphAsset graph )
    {
        _graph = std::move( graph );
        (void)compileGraph(); // 틀린 글은 오류 로그를 남기고 빈 그래프가 된다 - 시작이 "노드 없음" 으로 거절한다
    }

    bool DialogueRunnerComponent::compileGraph()
    {
        _listCompiled.clear();
        const string_view           sourceName = _graphPath.empty() ? string_view{ "DialogueRunner" } : string_view{ _graphPath };
        bool                        bValid     = true;
        const ConditionNameResolver names      = GameFlags::makeSubjectNameResolver(); // Branch 는 팩의 플래그 표에 선언된 플래그만 읽는다
        for ( const DialogueAssetNode& node : _graph._listNode )
        {
            const bool bBranch = node._type == DialogueAssetNodeType::Branch;
            const bool bAction = node._type == DialogueAssetNodeType::Action;
            if ( bBranch == false && bAction == false )
                continue;
            CompiledNode compiled;
            compiled._nodeID = node._id;
            if ( bBranch )
                bValid = ConditionExpr::compile( node._condition, sourceName, compiled._condition, names ) && bValid;
            else if ( node._actionCommand.empty() == false )
                bValid = GameActionCall::compileText( node._actionCommand, sourceName, compiled._action ) && bValid;
            _listCompiled.push_back( std::move( compiled ) );
        }
        if ( bValid == false )
        {
            _graph = DialogueGraphAsset{};
            _listCompiled.clear();
        }
        return bValid;
    }

    GameplayContext DialogueRunnerComponent::makeWorld( uint32 nodeID ) const
    {
        GameplayContext          world    = _world;
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pPlayer  = pManager != nullptr && _listener.isValid() ? pManager->resolveGameObject( _listener ) : nullptr;
        if ( pPlayer != nullptr )
        {
            PlayerConditions::fillForActions( *pPlayer, pManager, world );
            GameplayAuthorityInfo::setActionTarget( world, pPlayer ); // 대화의 동작(`ability.*` · `spell.*`)은 듣는 이에게 한다
        }
        else
        {
            GameConditions::fillWritableFlags( pManager, nullptr, world );
        }
        if ( _pFlags != nullptr )
        {
            // 러너에 준 플래그(`setFlags`)가 씬의 것을 덮는다 — 소유자 칸을 비워야 범위로 고르지 않고 이 표를 바로 쓴다.
            world.set<FlagOwnerContextKey>( nullptr );
            world.set<GameFlagsContextKey>( _pFlags );
            world.set<GameFlagsWriteContextKey>( _pFlags );
        }
        world.setSeed( GameConditions::makeSeed( static_cast<int32>( _transitionSerial ), static_cast<int32>( nodeID ) ) );
        return world;
    }

    bool DialogueRunnerComponent::startDialogue( uint32 startNodeID )
    {
        if ( _graph._listNode.empty() )
        {
            SW_LOG_WARNING_ID( "DialogueRunnerComponent.DialogueRunnerNoValidNodes", "DialogueRunner: No valid nodes in graph." );
            return false;
        }

        uint32 targetID = startNodeID;
        if ( targetID == 0 )
        {
            const DialogueAssetNode* pStart = _graph.findStartNode();
            targetID                        = ( pStart != nullptr ) ? pStart->_id : 0;
        }

        if ( targetID == 0 )
        {
            SW_LOG_WARNING_ID( "DialogueRunnerComponent.DialogueRunnerNoValidRoot", "DialogueRunner: No valid root or start node to execute." );
            return false;
        }

        _record.resetLostTrust(); // 새 시도
        _record.setMarkedStatement( 0 );
        executeNode( targetID );
        return true;
    }

    bool DialogueRunnerComponent::advance()
    {
        if ( _state != DialogueRunnerState::ShowingDialogue )
            return false;

        executeNode( findNextNode( _currentNodeID, DialogueStepInput{} ) );
        return true;
    }

    bool DialogueRunnerComponent::selectChoice( int32 choiceIndex )
    {
        if ( _state != DialogueRunnerState::WaitingForChoice )
            return false;

        // 없는 번호는 호출한 쪽의 잘못이다 - 대화를 끝내지 않고 선택을 계속 기다린다.
        if ( choiceIndex < 0 || static_cast<size_t>( choiceIndex ) >= _listCurrentChoice.size() )
            return false;

        const DialogueAssetNode* pNode = _graph.findNode( _currentNodeID );
        DialogueStepInput        input{};
        input._choiceIndex            = choiceIndex;
        const optional<uint32> nextID = ( pNode != nullptr ) ? _graph.findNextNodeID( *pNode, input ) : nullopt;
        if ( pNode != nullptr )
            _record.addChoice( DialogueChoiceRecord{ _currentNodeID, pNode->_speaker, choiceIndex, pNode->_bRemember } );
        if ( nextID.has_value() )
        {
            executeNode( nextID );
            return true;
        }

        stopDialogue();
        return false;
    }

    void DialogueRunnerComponent::stopDialogue()
    {
        ++_transitionSerial;
        const bool bWasActive = ( _state != DialogueRunnerState::Idle && _state != DialogueRunnerState::Finished );
        _state                = DialogueRunnerState::Idle;
        _currentNodeID        = 0;
        _currentSpeakerID     = kDialogueNoSpeaker;
        _currentSpeaker.clear();
        _currentText.clear();
        _listCurrentChoice.clear();
        _currentPose = hashed_string{};
        _bPerceiving = false;
        _shoutTimer.clear();
        _inspected      = hashed_string{};
        _revealTotal    = 0;
        _revealProgress = 0.0f;
        _choiceTimer.clear();
        removePostedSubtitle(); // 건너뛰거나 멈춘 대화의 줄이 남지 않는다
        playVoice( nullptr );
        holdExpression( nullptr );

        if ( bWasActive )
            notifyFinished();
    }

    void DialogueRunnerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( isWaiting() == false && _shoutTimer.isActive() == false )
            return;
        _tickDeltaSeconds = context.getDeltaTime().count(); // 틱 뒤 일은 값을 붙잡지 않는다(`TickContext::deferPostTickOnComponent`)
        context.deferPostTickOnComponent( *this, []( DialogueRunnerComponent& runner )
        { runner.update( GameSeconds{ runner._tickDeltaSeconds } ); } );
    }

    void DialogueRunnerComponent::update( GameSeconds deltaTime )
    {
        (void)_shoutTimer.update( deltaTime ); // 외침은 마지막 줄로 대화가 끝난 뒤에도 제 시간에 사라진다
        // 에디터 미리보기 줄(`previewLine`)은 노드가 없어 넘기지 않는다.
        if ( isWaiting() == false || _currentNodeID == 0 )
            return;
        const bool bLine = _state == DialogueRunnerState::ShowingDialogue;
        // 증언 문장은 선택지처럼 사람을 기다린다. 심문은 문장이 되돌아 도는 고리라 저절로 넘기면 끝나지 않는다.
        const bool bPlainLine = bLine && findCurrentStatement() == nullptr;
        if ( bPlainLine && _mode == DialoguePlaybackMode::Skip )
        {
            if ( _bSeenBefore )
                (void)advance();
            else
                _mode = DialoguePlaybackMode::Manual;
            return;
        }
        if ( isRevealing() )
        {
            stepReveal( deltaTime );
            return;
        }
        if ( _bPerceiving )
        {
            restartReveal(); // 놓쳤으면 다시 볼 수 있게 되풀이한다
            return;
        }
        if ( bLine )
        {
            const bool bAutoLine = bPlainLine && _mode == DialoguePlaybackMode::Auto;
            if ( bAutoLine && _autoTimer.update( deltaTime ) )
                (void)advance();
            return;
        }
        if ( _choiceTimer.update( deltaTime ) )
        {
            // 말하지 않은 것도 선택이다(워킹 데드의 침묵). 기본 출력 핀으로 간다.
            const DialogueAssetNode* pNode = _graph.findNode( _currentNodeID );
            if ( pNode != nullptr )
                _record.addChoice( DialogueChoiceRecord{ _currentNodeID, pNode->_speaker, DialogueChoiceRecord::kSilent, pNode->_bRemember } );
            executeNode( findNextNode( _currentNodeID, DialogueStepInput{} ) );
        }
    }

    bool DialogueRunnerComponent::confirm()
    {
        if ( isWaiting() && isRevealing() )
        {
            revealAll();
            return true;
        }
        return advance();
    }

    const DialogueAssetNode* DialogueRunnerComponent::findCurrentStatement() const
    {
        const DialogueAssetNode* pNode = _state == DialogueRunnerState::ShowingDialogue ? _graph.findNode( _currentNodeID ) : nullptr;
        return pNode != nullptr && pNode->_type == DialogueAssetNodeType::Statement ? pNode : nullptr;
    }

    bool DialogueRunnerComponent::press()
    {
        if ( findCurrentStatement() == nullptr )
            return false;
        DialogueStepInput input{};
        input._bPress                 = true;
        const optional<uint32> nextID = findNextNode( _currentNodeID, input );
        if ( nextID.has_value() == false )
            return false;
        _record.recordPress();
        executeNode( nextID );
        return true;
    }

    bool DialogueRunnerComponent::present( string_view evidenceID )
    {
        const DialogueAssetNode* pNode = findCurrentStatement();
        const hashed_string      clueID( evidenceID );
        if ( pNode == nullptr || _record.getEvidence().hasClue( clueID ) == false )
            return false;
        if ( pNode->_evidence == clueID )
        {
            DialogueStepInput input{};
            input._bPresent = true;
            executeNode( findNextNode( _currentNodeID, input ) );
            return true;
        }
        loseTrust( pNode->_penalty );
        return false;
    }

    void DialogueRunnerComponent::loseTrust( int32 penalty )
    {
        _record.recordWrongPresent( penalty );
        if ( getTrust() == 0 )
            executeNode( _graph._gameOverNode );
    }

    bool DialogueRunnerComponent::mark()
    {
        if ( findCurrentStatement() == nullptr )
            return false;
        _record.setMarkedStatement( _currentNodeID );
        return true;
    }

    bool DialogueRunnerComponent::presentContradiction()
    {
        const DialogueAssetNode* pNode  = findCurrentStatement();
        const uint32             marked = _record.getMarkedStatement();
        const bool               bOther = marked != 0 && marked != _currentNodeID;
        if ( pNode == nullptr || bOther == false )
            return false;
        const DialogueAssetNode* pMarked = _graph.findNode( marked );
        const bool               bHere   = pNode->_conflictNode == marked;
        const bool               bThere  = pMarked != nullptr && pMarked->_conflictNode == _currentNodeID;
        if ( bHere == false && bThere == false )
        {
            loseTrust( pNode->_penalty );
            return false;
        }
        _record.setMarkedStatement( 0 );
        DialogueStepInput input{};
        input._bPresent = true;
        executeNode( findNextNode( bHere ? _currentNodeID : marked, input ) );
        return true;
    }

    bool DialogueRunnerComponent::grantRecordItem( const hashed_string& evidenceID, int32 revision )
    {
        const DialogueRecordItem* pEvidence = _graph.findRecordItem( evidenceID );
        const bool                bRevision = pEvidence != nullptr && 0 <= revision && static_cast<size_t>( revision ) < pEvidence->_listDescription.size();
        if ( bRevision == false )
            return false;
        (void)_record.getEvidence().addClue( evidenceID, revision ); // 이미 가진 개정이면 그대로다
        return true;
    }

    bool DialogueRunnerComponent::perceive()
    {
        const DialogueAssetNode* pNode = findCurrentStatement();
        if ( pNode == nullptr || pNode->_tellTo <= pNode->_tellFrom )
            return false;
        _bPerceiving = _bPerceiving == false;
        restartReveal();
        return true;
    }

    bool DialogueRunnerComponent::catchTic()
    {
        const DialogueAssetNode* pNode     = findCurrentStatement();
        const bool               bWatching = _bPerceiving && _revealTotal != 0;
        if ( pNode == nullptr || bWatching == false )
            return false;
        if ( isTicShowing() )
        {
            DialogueStepInput input{};
            input._bPresent = true;
            executeNode( findNextNode( _currentNodeID, input ) );
            return true;
        }
        loseTrust( pNode->_penalty );
        return false;
    }

    bool DialogueRunnerComponent::isTicShowing() const
    {
        const DialogueAssetNode* pNode     = findCurrentStatement();
        const bool               bWatching = _bPerceiving && _revealTotal != 0;
        if ( pNode == nullptr || bWatching == false )
            return false;
        const float32 shown = _revealProgress / static_cast<float32>( _revealTotal );
        return pNode->_tellFrom <= shown && shown <= pNode->_tellTo;
    }

    const string& DialogueRunnerComponent::getShoutText() const
    {
        static const string s_empty{};
        return isShouting() ? _shoutText : s_empty;
    }

    int32 DialogueRunnerComponent::countLocks() const
    {
        const DialogueAssetNode* pNode = isWaiting() ? _graph.findNode( _currentNodeID ) : nullptr;
        return pNode != nullptr ? pNode->_locks : 0;
    }

    bool DialogueRunnerComponent::inspect( string_view evidenceID )
    {
        const hashed_string clueID( evidenceID );
        if ( _record.getEvidence().hasClue( clueID ) == false )
            return false;
        _inspected    = clueID;
        _inspectYaw   = 0.0f;
        _inspectPitch = 0.0f;
        return true;
    }

    bool DialogueRunnerComponent::rotateEvidence( float32 yawDelta, float32 pitchDelta )
    {
        if ( _inspected.empty() )
            return false;
        _inspectYaw   = DialogueRunnerComponentInternal::wrapDegrees( _inspectYaw + yawDelta );
        _inspectPitch = DialogueRunnerComponentInternal::wrapDegrees( _inspectPitch + pitchDelta );
        return true;
    }

    bool DialogueRunnerComponent::examineRecordItem()
    {
        const DialogueRecordItem* pEvidence = _inspected.empty() ? nullptr : _graph.findRecordItem( _inspected );
        if ( pEvidence == nullptr || pEvidence->_detailTolerance <= 0.0f )
            return false;
        const float32 yawOff   = DialogueRunnerComponentInternal::wrapDegrees( _inspectYaw - pEvidence->_detailYaw );
        const float32 pitchOff = DialogueRunnerComponentInternal::wrapDegrees( _inspectPitch - pEvidence->_detailPitch );
        const bool    bFacing  = MathUtil::abs( yawOff ) <= pEvidence->_detailTolerance && MathUtil::abs( pitchOff ) <= pEvidence->_detailTolerance;
        return bFacing && grantRecordItem( _inspected, pEvidence->_detailRevision );
    }

    bool DialogueRunnerComponent::rewind()
    {
        if ( findCurrentStatement() == nullptr )
            return false;
        for ( const DialogueAssetLink& link : _graph._listLink )
        {
            const bool bIntoCurrent = DialogueGraphAsset::decodePinNodeID( link._toPin ) == _currentNodeID;
            if ( bIntoCurrent == false || DialogueGraphAsset::decodePinOffset( link._fromPin ) != DialogueGraphAsset::kPinOffsetOut )
                continue;
            const uint32             fromID = DialogueGraphAsset::decodePinNodeID( link._fromPin );
            const DialogueAssetNode* pFrom  = _graph.findNode( fromID );
            if ( pFrom != nullptr && pFrom->_type == DialogueAssetNodeType::Statement )
            {
                executeNode( fromID );
                return true;
            }
        }
        return false;
    }

    bool DialogueRunnerComponent::setPlaybackMode( string_view modeName )
    {
        const optional<DialoguePlaybackMode> mode = EnumNameCache::tryParseEnum<DialoguePlaybackMode>( modeName );
        if ( mode.has_value() == false )
            return false;
        _mode = *mode;
        return true;
    }

    int32 DialogueRunnerComponent::getTrust() const
    {
        const int32 remaining = _graph._maxTrust - _record.getLostTrust();
        return remaining > 0 ? remaining : 0;
    }

    const string& DialogueRunnerComponent::getRevealedText() const
    {
        const LocalizationSubsystem* const pLocalization = GameInstanceSubsystem::findSubsystem<LocalizationSubsystem>();
        const uint32                       textRevision  = pLocalization != nullptr ? pLocalization->getTextRevision() : 0;
        const uint32                       shownCount    = isRevealing() ? static_cast<uint32>( _revealProgress ) : _revealTotal;
        RevealedTextCache&                 cache         = _revealedText;
        const bool                         bSameInput    = cache._textRevision == textRevision && cache._shownCount == shownCount && cache._source == _currentText;
        if ( bSameInput )
            return cache._text;
        cache._source       = _currentText;
        cache._shownCount   = shownCount;
        cache._textRevision = textRevision;
        cache._text         = LocalizedText::resolve( pLocalization, _currentText );
        // 다 나온 줄은 자르지 않는다. `_revealTotal` 은 타자를 시작한 언어의 글자 수라, 언어를 바꾼 뒤 그 수로 자르면 긴 쪽 글이 잘린다.
        if ( isRevealing() )
            cache._text = cache._text.substr( 0, StringUtil::getCodepointByteOffset( cache._text, shownCount ) );
        return cache._text;
    }

    void DialogueRunnerComponent::restartReveal()
    {
        _revealTotal    = StringUtil::countCodepoints( LocalizedText::resolveNow( _currentText ) );
        _revealProgress = 0.0f;
        if ( DialogueRunnerComponentInternal::getCharsPerSecond( _graph.findSpeaker( _currentSpeakerID ) ) <= 0.0f )
            revealAll();
        _autoTimer.start( _autoDelay );
    }

    void DialogueRunnerComponent::stepReveal( GameSeconds deltaTime )
    {
        using Internal                  = DialogueRunnerComponentInternal;
        const DialogueSpeaker* pSpeaker = _graph.findSpeaker( _currentSpeakerID );
        const float32          speed    = Internal::getCharsPerSecond( pSpeaker );
        const uint32           before   = static_cast<uint32>( _revealProgress );
        _revealProgress += deltaTime.count() * speed * ( _bPerceiving ? Internal::kPerceiveSpeed : 1.0f );
        if ( isRevealing() == false )
            revealAll();
        const bool bTicked = static_cast<uint32>( _revealProgress ) / Internal::kCharsPerTypeSound != before / Internal::kCharsPerTypeSound;
        if ( bTicked == false )
            return;
        // 화자 오브젝트의 외형이 고른 목소리가 있으면 그래프 화자의 타자음을 덮는다(발더스 게이트 3 의 캐릭터 목소리 고르기 자리).
        GameObject* const                         pObject     = findSpeakerObject( _currentSpeakerID );
        const CharacterAppearanceComponent* const pAppearance = pObject != nullptr ? pObject->getComponent<CharacterAppearanceComponent>() : nullptr;
        const hashed_string                       voiceSound  = pAppearance != nullptr ? pAppearance->findVoiceSound() : hashed_string{};
        if ( voiceSound.empty() == false )
        {
            ++_voicedTypeSoundCount;
            (void)GameSound::postEvent( voiceSound );
        }
        else if ( pSpeaker != nullptr && pSpeaker->_typeSound.empty() == false )
        {
            (void)GameSound::postEvent( pSpeaker->_typeSound );
        }
    }

    void DialogueRunnerComponent::enterLine( const DialogueAssetNode& node )
    {
        _bSeenBefore = _record.hasSeen( node._id );
        _record.markSeen( node._id );
        string     shown   = node._text;
        const bool bMasked = maskLine( shown );
        _record.addLine( _graph.getSpeakerName( node._speaker ), shown, node._id );
        if ( node._grant.empty() == false )
            (void)_record.getEvidence().addClue( node._grant, node._grantRevision ); // 이미 가진 개정이면 그대로다
        _record.restoreTrust( node._trustRestore );
        closeInspect(); // 줄이 뜨면 3D 살피기 모델이 화면을 가리지 않는다
        _shoutText = node._shout;
        if ( node._shout.empty() )
            _shoutTimer.clear();
        else
            _shoutTimer.start( DialogueRunnerComponentInternal::kShoutTime );

        if ( node._music.empty() == false )
            (void)GameSound::playMusic( node._music.getAssetID() );
        if ( node._shoutSound.empty() == false )
            (void)GameSound::play( node._shoutSound.getAssetID() );
        playVoice( bMasked ? nullptr : &node ); // 가린 줄은 음성도 내지 않는다(입모양은 멈춘다)
        GameObjectManager* pManager = findMutableManager();
        if ( node._shake > 0.0f && pManager != nullptr )
        {
            CameraShakeRequest request{};
            request._amplitude = node._shake;
            pManager->getCameraRegistry().getShakeChannel().broadcast( request );
        }
    }

    bool DialogueRunnerComponent::maskLine( string& inoutText )
    {
        ContentRatingSubsystem* const pRating = GameInstanceSubsystem::findSubsystem<ContentRatingSubsystem>();
        if ( pRating == nullptr )
            return false;
        string shown = LocalizedText::resolveNow( inoutText );
        if ( pRating->maskProfanity( shown ) == false )
            return false;
        inoutText = std::move( shown );
        return true;
    }

    FacialAnimationComponent* DialogueRunnerComponent::findFace( GameObjectHandle object ) const
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pObject  = pManager != nullptr && object.isValid() ? pManager->resolveGameObject( object ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<FacialAnimationComponent>() : nullptr;
    }

    void DialogueRunnerComponent::playVoice( const DialogueAssetNode* pNode )
    {
        FacialAnimationComponent* pFace = findFace( _voiceObject );
        if ( pFace != nullptr )
            pFace->stopSpeaking();
        _voiceObject = GameObjectHandle{};
        if ( _narrationPlayingID.isValid() )
            GameSound::stop( _narrationPlayingID, ISoundPlayer::kEventFade );
        _narrationPlayingID = SoundPlayingID{};
        if ( pNode == nullptr || pNode->_voice.empty() )
            return;

        GameObject* const pSpeaker = findSpeakerObject( pNode->_speaker );
        pFace                      = pSpeaker != nullptr ? pSpeaker->getComponent<FacialAnimationComponent>() : nullptr;
        if ( pFace != nullptr )
        {
            if ( pFace->speak( pNode->_voice.getAssetID() ) ) // 소리도 얼굴이 낸다. 실패는 얼굴이 로그에 남긴다
                _voiceObject = pSpeaker->getHandle();
            return;
        }
        ISoundPlayer* const pSound = GameInstanceSubsystem::findSubsystem<ISoundPlayer>(); // 얼굴 없는 화자(내레이션)는 소리만
        if ( pSound != nullptr )
            _narrationPlayingID = pSound->play( pNode->_voice.getAssetID(), hashed_string{}, &getOwner() );
    }

    void DialogueRunnerComponent::holdExpression( const DialogueAssetNode* pNode )
    {
        FacialAnimationComponent* pFace = findFace( _expressionObject );
        if ( pFace != nullptr )
            (void)pFace->setExpressionWeight( _expressionName, 0.0f ); // 걸 때 리그에 있던 이름이다
        _expressionObject = GameObjectHandle{};
        _expressionName   = hashed_string{};
        if ( pNode == nullptr || pNode->_expression.empty() )
            return;

        GameObject* const pSpeaker = findSpeakerObject( pNode->_speaker );
        pFace                      = pSpeaker != nullptr ? pSpeaker->getComponent<FacialAnimationComponent>() : nullptr;
        if ( pFace == nullptr )
            return;
        if ( pFace->setExpressionWeight( pNode->_expression, 1.0f ) )
        {
            _expressionObject = pSpeaker->getHandle();
            _expressionName   = pNode->_expression;
        }
        else
        {
            SW_LOG_WARNING_ID( "DialogueRunnerComponent.ExpressionNotInRig", "Node %#: speaker '%#' has no expression '%#' in its facial rig.", pNode->_id, pSpeaker->getName().c_str(), pNode->_expression.c_str() );
        }
    }

    bool DialogueRunnerComponent::rollCheck( const DialogueAssetNode& node )
    {
        const GameFlags*                    pFlags   = GameConditions::findFlags( makeWorld( node._id ), node._checkStat ); // 능력치를 적지 않은 판정은 빈 이름이라 0 이다
        const int32                         modifier = pFlags != nullptr ? pFlags->getFlag( node._checkStat ) : 0;
        const optional<DialogueCheckRecord> previous = _record.findCheck( node._id );
        if ( previous.has_value() )
        {
            if ( previous->_bSuccess )
                return true;
            if ( node._bOneShot || modifier <= previous->_modifier )
                return false;
        }
        int32 roll = _checkRandom.nextInt( 1, DialogueRunnerComponentInternal::kDieSides );
        if ( node._checkEdge != DialogueRollMode::Normal )
        {
            const int32 other = _checkRandom.nextInt( 1, DialogueRunnerComponentInternal::kDieSides );
            const bool  bHigh = node._checkEdge == DialogueRollMode::Advantage;
            roll              = ( other > roll ) == bHigh ? other : roll;
        }
        // 자연 20 은 늘 성공, 자연 1 은 늘 실패(발더스 게이트 3)
        const bool bNatural = roll == DialogueRunnerComponentInternal::kDieSides;
        const bool bPassed  = roll != 1 && roll + modifier >= node._checkDifficulty;
        const bool bSuccess = bNatural || bPassed;
        _record.setCheck( DialogueCheckRecord{ node._id, roll, modifier, bSuccess } );
        return bSuccess;
    }

    // NOLINTNEXTLINE(performance-unnecessary-value-param): 에디터가 리플렉션으로 부르는 `EditorPreview = "DialogueLine"` 계약의 인자 꼴( string, uint32, string )이다(`EditorViewportPreview`)
    GameObjectHandle DialogueRunnerComponent::previewLine( string graphPath, uint32 speakerID, string text )
    {
        if ( _graphPath.path() != graphPath )
            return GameObjectHandle{}; // 다른 그래프를 돌리는 러너다
        _state            = DialogueRunnerState::ShowingDialogue;
        _currentSpeakerID = speakerID;
        _currentSpeaker   = _graph.getSpeakerName( speakerID );
        _currentText      = std::move( text );
        (void)maskLine( _currentText );
        _listCurrentChoice.clear();
        notifyLine();
        const GameObject* pSpeaker = findSpeakerObject( speakerID );
        return pSpeaker != nullptr ? pSpeaker->getHandle() : GameObjectHandle{};
    }

    GameObject* DialogueRunnerComponent::findSpeakerObject( uint32 speakerID ) const
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr || speakerID == kDialogueNoSpeaker )
            return nullptr;
        const DialogueSpeakerContextKey* pSlot = VectorUtil::findBy<&DialogueSpeakerContextKey::_speaker>( _listSpeakerSlot, speakerID );
        return pSlot != nullptr && pSlot->_object.isValid() ? pManager->resolveGameObject( pSlot->_object ) : nullptr;
    }

    void DialogueRunnerComponent::setSpeakerObject( uint32 speakerID, GameObjectHandle object )
    {
        VectorUtil::removeIf( _listSpeakerSlot, [speakerID]( const DialogueSpeakerContextKey& slot )
        { return slot._speaker == speakerID; } );
        if ( object.isValid() )
            _listSpeakerSlot.push_back( DialogueSpeakerContextKey{ speakerID, object } );
    }

    void DialogueRunnerComponent::setFlags( GameFlags* pFlags )
    {
        _pFlags = pFlags;
    }

    DialogueRunnerState DialogueRunnerComponent::getState() const
    {
        return _state;
    }

    uint32 DialogueRunnerComponent::getCurrentNodeID() const
    {
        return _currentNodeID;
    }

    const string& DialogueRunnerComponent::getCurrentSpeaker() const
    {
        return _currentSpeaker;
    }

    const string& DialogueRunnerComponent::getCurrentText() const
    {
        return _currentText;
    }

    const vector<string>& DialogueRunnerComponent::getCurrentChoices() const
    {
        return _listCurrentChoice;
    }

    void DialogueRunnerComponent::notifyLine()
    {
        if ( _bPostSubtitles )
        {
            // 자막은 화면 스택 위의 엔진 서비스다 — 게임 코드는 창구만 안다. 창구가 없으면(전용 서버) 보일 곳이 없다. 새 줄이 앞 줄을 바꾼다.
            removePostedSubtitle();
            ISubtitleSink* pSubtitles = findSubtitleSink();
            if ( pSubtitles != nullptr && _currentText.empty() == false )
                _postedSubtitleID = pSubtitles->postSubtitle( _currentSpeaker, _currentText, Duration::zero() ); // 읽기 시간
        }
        if ( _onLine.isBound() == false )
            return;

        // 사본을 넘긴다. 델리게이트는 `const string&` 를 받는데 그것이 이 객체의 멤버를
        // 그대로 가리키면, 핸들러가 그 안에서 `advance()` · `stopDialogue()` · `startDialogue()`
        // 를 부르는 순간 자기가 받은 참조가 바뀌거나 비워진다. 대화 UI 에서 "이 줄을 보고
        // 바로 다음으로 넘긴다" 는 가장 흔한 사용법이고, 그러면 핸들러가 돌아와서 읽는 `text`
        // 는 방금 받은 줄이 아니라 다음 줄이다(재할당이 일어났으면 그마저도 아니다).
        const string                 speaker = _currentSpeaker;
        const string                 text    = _currentText;
        const OnDialogueLineDelegate onLine  = _onLine; // 핸들러가 안에서 칸을 떼어도 부르는 델리게이트는 산다
        onLine( speaker, text );
    }

    ISubtitleSink* DialogueRunnerComponent::findSubtitleSink() const
    {
        return _pSubtitleSinkOverride != nullptr ? _pSubtitleSinkOverride : GameInstanceSubsystem::findSubsystem<ISubtitleSink>();
    }

    void DialogueRunnerComponent::removePostedSubtitle()
    {
        if ( _postedSubtitleID == 0 )
            return;
        if ( ISubtitleSink* pSubtitles = findSubtitleSink() )
            pSubtitles->removeSubtitle( _postedSubtitleID );
        _postedSubtitleID = 0;
    }

    void DialogueRunnerComponent::notifyChoices()
    {
        if ( _onChoices.isBound() == false )
            return;

        // 위와 같은 이유다. 이쪽은 더 나쁜데, 핸들러가 목록을 돌면서 `selectChoice()` 를
        // 부르면 그 순간 `_listCurrentChoice` 가 비워지고 다시 채워진다.
        const vector<string>            listChoice = _listCurrentChoice;
        const OnDialogueChoicesDelegate onChoices  = _onChoices;
        onChoices( listChoice );
    }

    bool DialogueRunnerComponent::evaluateCondition( uint32 nodeID ) const
    {
        const CompiledNode* pCompiled = VectorUtil::findBy<&CompiledNode::_nodeID>( _listCompiled, nodeID );
        return pCompiled != nullptr && pCompiled->_condition.evaluate( makeWorld( nodeID ) );
    }

    void DialogueRunnerComponent::executeAction( uint32 nodeID, string actionCommand )
    {
        const CompiledNode* pCompiled = VectorUtil::findBy<&CompiledNode::_nodeID>( _listCompiled, nodeID );
        if ( pCompiled == nullptr || pCompiled->_action.isValid() == false )
            return;
        const GameActionCall call = pCompiled->_action; // 핸들러가 그래프를 갈아도 호출은 산다(칸은 나눠 든다)
        ActionContext        context;
        context._world  = makeWorld( nodeID );
        context._pOwner = this;

        // 값으로 받는다. `const string&` 로 받으면 `node._actionCommand`, 곧 `_graph` 가 가진
        // 문자열을 가리킨다. 아래 `_onEvent` 핸들러가 `loadGraphFile()` 로 그래프를 갈면
        // 그 참조는 죽은 메모리가 되는데, 그 뒤로도 계속 읽는다(`startsWith` · `substr`).
        SW_LOG_TRACE_ID( "DialogueRunnerComponent.ExecuteAction", "Execute Action: %#", actionCommand );
        if ( _onEvent.isBound() )
        {
            const OnDialogueEventDelegate onEvent = _onEvent;
            onEvent( actionCommand );
        }

        // 대화는 사람을 기다릴 뿐 동작을 기다리지 않는다 — `Running` 은 끝난 것으로 본다. 플래그 저장소가 없는 러너의 `flag.*` 실패는 정상이다.
        (void)call.invoke( context );
    }

    void DialogueRunnerComponent::finishDialogue()
    {
        _state = DialogueRunnerState::Finished;
        removePostedSubtitle();
        playVoice( nullptr );
        holdExpression( nullptr );
        notifyFinished();
    }

    void DialogueRunnerComponent::notifyFinished()
    {
        if ( _onFinished.isBound() == false )
            return;
        const DialogueFinishedDelegate onFinished = _onFinished;
        onFinished();
    }

    optional<uint32> DialogueRunnerComponent::findNextNode( uint32 nodeID, const DialogueStepInput& input ) const
    {
        // 노드를 다시 찾는다 — Action 핸들러가 그래프를 갈았으면 앞서 찾은 노드 참조는 죽은 메모리다.
        const DialogueAssetNode* pNode = _graph.findNode( nodeID );
        return pNode != nullptr ? _graph.findNextNodeID( *pNode, input ) : nullopt;
    }

    void DialogueRunnerComponent::executeNode( optional<uint32> startNodeID )
    {
        // 재귀로 따라가면 깊이 제한에 닿기 전에 스택이 넘친다(Debug 에서 프레임이 크다) — 지나가는 노드는 반복으로 돈다.
        optional<uint32> nodeID = startNodeID;
        for ( int32 chainedCount = 0; chainedCount <= kMaxChainedNodes; ++chainedCount )
        {
            if ( runNode( nodeID, nodeID ) == false )
                return;
        }
        SW_LOG_WARNING_ID( "DialogueRunnerComponent.DialogueRunnerCyclicNodeTransition", "DialogueRunner: Cyclic node transition detected at node %#; breaking loop.", nodeID.value_or( 0 ) );
        finishDialogue();
    }

    void DialogueRunnerComponent::showNode( const DialogueAssetNode& node )
    {
        _currentSpeakerID = node._speaker;
        _currentSpeaker   = _graph.getSpeakerName( node._speaker );
        _currentText      = node._text;
        (void)maskLine( _currentText );
        _currentPose = node._pose;
        holdExpression( &node );
        _listCurrentChoice.clear();
        _bPerceiving = false;
        restartReveal(); // 알림 전에 — 핸들러가 바로 넘길 수 있다
        if ( node._type == DialogueAssetNodeType::Choice )
        {
            _listCurrentChoice = node._listChoice;
            for ( string& choice : _listCurrentChoice )
            {
                (void)maskLine( choice );
            }
            notifyChoices();
            return;
        }
        notifyLine();
    }

    bool DialogueRunnerComponent::runNode( optional<uint32> nextNodeID, optional<uint32>& outNextNodeID )
    {
        ++_transitionSerial;
        if ( nextNodeID.has_value() == false )
        {
            finishDialogue();
            return false;
        }
        const uint32 nodeID = *nextNodeID;

        const DialogueAssetNode* pNode = _graph.findNode( nodeID );
        if ( pNode == nullptr )
        {
            SW_LOG_WARNING_ID( "DialogueRunnerComponent.NodeNotFoundGraph", "Node %# not found in graph.", nodeID );
            finishDialogue();
            return false;
        }

        _currentNodeID                = nodeID;
        const DialogueAssetNode& node = *pNode;
        DialogueStepInput        input{};

        switch ( node._type )
        {
            case DialogueAssetNodeType::Start:
            {
                break;
            }
            case DialogueAssetNodeType::Dialogue:
            case DialogueAssetNodeType::Statement:
            {
                _state = DialogueRunnerState::ShowingDialogue;
                _choiceTimer.clear();
                enterLine( node );
                showNode( node );
                return false;
            }
            case DialogueAssetNodeType::Choice:
            {
                _state = DialogueRunnerState::WaitingForChoice;
                _choiceTimer.start( node._timeLimit );
                enterLine( node );
                showNode( node );
                return false;
            }
            case DialogueAssetNodeType::Check:
            {
                input._bConditionMet = rollCheck( node );
                break;
            }
            case DialogueAssetNodeType::Branch:
            {
                input._bConditionMet = evaluateCondition( nodeID );
                break;
            }
            case DialogueAssetNodeType::Action:
            {
                // 핸들러가 그 안에서 대화를 멈추거나 · 다시 시작하거나 · 진행시켰으면 여기서 더 가지 않는다.
                // 상태 값으로는 알 수 없다 — 첫 대사 전의 Action 은 원래 Idle 에서 돈다.
                const uint32 serialBeforeAction = _transitionSerial;
                executeAction( nodeID, node._actionCommand );
                if ( _transitionSerial != serialBeforeAction )
                    return false;
                break;
            }
            case DialogueAssetNodeType::End:
            {
                finishDialogue();
                return false;
            }
            case DialogueAssetNodeType::Count:
            {
                SW_LOG_WARNING_ID( "DialogueRunnerComponent.DialogueRunnerNodeUnknownType", "DialogueRunner: node %# has unknown type %#; finishing the dialogue.", nodeID, static_cast<uint32>( node._type ) );
                finishDialogue();
                return false;
            }
        }

        outNextNodeID = findNextNode( nodeID, input );
        return true;
    }
} // namespace sw

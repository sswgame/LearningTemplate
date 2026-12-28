#include "pch.h"

#include "Game/Framework/Client/Dialogue/CaseViewComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Radians.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/HUD/HUDControllerComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/GameCommandCall.h"
#include "Game/Framework/Runtime/Gameplay/Deduction/ForensicComponent.h"
#include "Game/Framework/Runtime/Gameplay/Deduction/InvestigationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct CaseViewComponentInternal
        {
            static constexpr float32 kTurnStep   = 45.0f; ///< 살피는 증거를 한 번에 돌리는 각(도)
            static constexpr float32 kTwitchRoll = 14.0f; ///< 버릇이 보이는 동안 증인이 기우는 각(도)

            static string resolve( const string& text ) { return LocalizedText::resolveNow( text ); }

            /** @brief 줄 하나를 붙입니다. @p pCommand 는 누르면 부를 `CaseViewComponent` 의 줄 명령 함수 이름이고, 없으면 글자 줄입니다. */
            static void addRow( vector<PanelRow>& outRows, string label, const utf8* pCommand = nullptr, const hashed_string& id = hashed_string{}, int32 argument = 0 )
            {
                outRows.push_back( PanelRow{ std::move( label ), id, PanelRow::makeCommand( pCommand ), argument } );
            }

            /** @brief 법정 기록의 @p index 번째 증거 id 입니다. 없는 자리면 빈 글입니다. */
            static string_view findClue( const DialogueRunnerComponent& runner, int32 index )
            {
                const vector<ClueEntry>& clues = runner.getRecord().getEvidence().getClues();
                return VectorUtil::isValidIndex( clues, index ) ? clues[static_cast<size_t>( index )]._id.view() : string_view{};
            }

            static string join( string_view head, const string& tail )
            {
                StringBuilder<constant::buffer::kMax512> builder;
                builder.appendFormat( "%#  %#", head, tail );
                return builder.toString();
            }

            /** @brief 증거 줄 아래에 들여 쓴 줄의 글입니다(@p pLabelKey 는 현지화 키). 들여쓰기는 표의 글이 정한다. */
            static string makeSubRow( const utf8* pLabelKey ) { return SW_LOCALIZED_MESSAGE( "Case", "SubRow" ).addKey( "label", pLabelKey ).str(); }

            /** @brief 증거의 지금 개정 이름 · 설명입니다. */
            static string getEvidenceName( const DialogueRunnerComponent& runner, const hashed_string& id )
            {
                const DialogueRecordItem* pEvidence = runner.getGraph().findRecordItem( id );
                return pEvidence != nullptr ? resolve( pEvidence->_name ) : string( id.c_str() );
            }
        };
    } // namespace

    CaseViewComponent::CaseViewComponent( GameObject& owner )
        : Component{ owner }
        , _menu{}
    {
        setCanEverTick( true );
    }

    void CaseViewComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( CaseViewComponent& view, GameObjectManager& manager )
        { view.update( manager ); } );
    }

    void CaseViewComponent::onEndPlay()
    {
        _menu = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool CaseViewComponent::showPage( string_view pageName )
    {
        // 쪽을 바꾸면 살피기를 닫고 넘기기 방식을 바꾼다(러너 상태) — 고른 줄과 같이 기록한다.
        return submit( hashed_string( SW_FUNCTION_NAME_TEXT( CaseViewComponent, openPage ) ), hashed_string( pageName ), 0 );
    }

    bool CaseViewComponent::pickRow( int32 row )
    {
        vector<PanelRow> rows;
        populateRows( rows );
        const bool bInRange = 0 <= row && row < static_cast<int32>( rows.size() );
        if ( bInRange == false )
            return false;
        const PanelRow& picked = rows[static_cast<size_t>( row )];
        return picked._command.empty() == false && submit( picked._command, picked._id, picked._argument );
    }

    bool CaseViewComponent::submit( const hashed_string& command, const hashed_string& id, int32 argument )
    {
        // 줄 번호는 지금 쪽 · 언어에 매여 있어 싣지 않는다. 그 줄이 부르는 함수의 이름과 인자를 싣는다(번호는 명령을 끼워 넣으면 뜻이 바뀐다).
        BitWriter bytes;
        if ( GameCommandCall::write( bytes, command.view(), id, argument ) == false )
            return false;
        optional<bool> done = nullopt;
        (void)ControlSystem::acceptCommand( getOwner(), bytes, [this, &bytes, &done]( const AcceptedGameCommand& /*accepted*/ )
        {
            BitReader reader( bytes.getBytes().data(), bytes.getByteCount() );
            done = runRecordedCommand( reader );
        } );
        return done.has_value() && *done;
    }

    void CaseViewComponent::receiveCommand( BitReader& reader, const AcceptedGameCommand& /*accepted*/ )
    {
        // 깨졌거나 명령이 아닌 이름은 `GameCommandCall` 이 알린다. 라이브에서 거절된 명령은 재생에서도 거절된다
        (void)runRecordedCommand( reader );
    }

    optional<bool> CaseViewComponent::runRecordedCommand( BitReader& reader )
    {
        const TypeInfo* const pType = getCachedTypeInfo();
        if ( pType == nullptr )
            return nullopt;
        // 컴포넌트는 기반이 하나라 기반 주소가 객체 주소다(반사 호출기는 `void*` 를 그 형식으로 읽는다).
        return GameCommandCall::invoke<bool>( reader, *pType, this );
    }

    bool CaseViewComponent::openPage( const hashed_string& id, int32 /*argument*/ )
    {
        const optional<CaseViewPage> page = tryParseEnum<CaseViewPage>( id.view() );
        if ( page.has_value() == false )
            return false;
        _page                            = *page;
        DialogueRunnerComponent* pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr )
            return true;
        if ( _page != CaseViewPage::Record )
            pRunner->closeInspect();
        if ( _page == CaseViewPage::Log )
            (void)pRunner->setPlaybackMode( "Manual" ); // 이력을 읽는 동안 자동 넘김이 지나가지 않는다
        return true;
    }

    bool CaseViewComponent::confirm( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->confirm();
    }

    bool CaseViewComponent::choose( const hashed_string& /*id*/, int32 argument )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->selectChoice( argument );
    }

    bool CaseViewComponent::setMode( const hashed_string& id, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->setPlaybackMode( id.view() );
    }

    bool CaseViewComponent::press( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->press();
    }

    bool CaseViewComponent::present( const hashed_string& id, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->present( id.view() );
    }

    bool CaseViewComponent::rewind( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->rewind();
    }

    bool CaseViewComponent::mark( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->mark();
    }

    bool CaseViewComponent::contrast( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->presentContradiction();
    }

    bool CaseViewComponent::perceive( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->perceive();
    }

    bool CaseViewComponent::catchTic( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->catchTic();
    }

    bool CaseViewComponent::inspect( const hashed_string& id, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->inspect( id.view() );
    }

    bool CaseViewComponent::rotate( const hashed_string& /*id*/, int32 argument )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        const float32                  step    = CaseViewComponentInternal::kTurnStep;
        return pRunner != nullptr && pRunner->rotateEvidence( argument == 0 ? step : 0.0f, argument == 1 ? step : 0.0f );
    }

    bool CaseViewComponent::look( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->examineRecordItem();
    }

    bool CaseViewComponent::move( const hashed_string& id, int32 /*argument*/ )
    {
        InvestigationComponent* const pInvestigation = getOwner().getComponent<InvestigationComponent>();
        return pInvestigation != nullptr && pInvestigation->move( id.view() );
    }

    bool CaseViewComponent::examine( const hashed_string& id, int32 /*argument*/ )
    {
        InvestigationComponent* const pInvestigation = getOwner().getComponent<InvestigationComponent>();
        return pInvestigation != nullptr && pInvestigation->examine( id.view() );
    }

    bool CaseViewComponent::showClue( const hashed_string& id, int32 argument )
    {
        InvestigationComponent* const        pInvestigation = getOwner().getComponent<InvestigationComponent>();
        const DialogueRunnerComponent* const pRunner        = getOwner().getComponent<DialogueRunnerComponent>();
        const string_view                    clue           = pRunner != nullptr ? CaseViewComponentInternal::findClue( *pRunner, argument ) : string_view{};
        return pInvestigation != nullptr && clue.empty() == false && pInvestigation->show( id.view(), clue );
    }

    bool CaseViewComponent::connectClue( const hashed_string& id, int32 argument )
    {
        InvestigationComponent* const        pInvestigation = getOwner().getComponent<InvestigationComponent>();
        const DialogueRunnerComponent* const pRunner        = getOwner().getComponent<DialogueRunnerComponent>();
        const string_view                    clue           = pRunner != nullptr ? CaseViewComponentInternal::findClue( *pRunner, argument ) : string_view{};
        return pInvestigation != nullptr && clue.empty() == false && pInvestigation->connect( id.view(), clue );
    }

    bool CaseViewComponent::beginTest( const hashed_string& id, int32 /*argument*/ )
    {
        ForensicComponent* const pForensic = getOwner().getComponent<ForensicComponent>();
        return pForensic != nullptr && pForensic->begin( id.view() );
    }

    bool CaseViewComponent::applyTest( const hashed_string& /*id*/, int32 argument )
    {
        ForensicComponent* const  pForensic = getOwner().getComponent<ForensicComponent>();
        const ForensicTest* const pTest     = pForensic != nullptr ? pForensic->findActive() : nullptr;
        return pTest != nullptr && pForensic->apply( argument % pTest->_width, argument / pTest->_width );
    }

    bool CaseViewComponent::matchTest( const hashed_string& id, int32 /*argument*/ )
    {
        ForensicComponent* const pForensic = getOwner().getComponent<ForensicComponent>();
        return pForensic != nullptr && pForensic->match( id.view() );
    }

    uint32 CaseViewComponent::countRows() const
    {
        vector<PanelRow>         rows;
        DialogueRunnerComponent* pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr )
            return 0;
        if ( _page == CaseViewPage::Actions )
            populateActionRows( *pRunner, rows );
        else if ( _page == CaseViewPage::Record )
            populateRecordRows( *pRunner, rows );
        else
            return static_cast<uint32>( pRunner->getRecord().getBacklog().size() ) + 1;
        return static_cast<uint32>( rows.size() );
    }

    bool CaseViewComponent::isObjectOn( GameObjectHandle handle ) const
    {
        const GameObjectManager* pManager = getOwner().getManager();
        const GameObject*        pObject  = pManager != nullptr && handle.isValid() ? pManager->resolveGameObject( handle ) : nullptr;
        return pObject != nullptr && pObject->isActiveSelf();
    }

    bool CaseViewComponent::isModelShown() const
    {
        const DialogueRunnerComponent* pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr )
            return false;
        const CaseInspectModel* pModel = VectorUtil::findBy<&CaseInspectModel::_evidence>( _models, pRunner->getInspected() );
        return pModel != nullptr && isObjectOn( pModel->_object );
    }

    void CaseViewComponent::update( GameObjectManager& manager )
    {
        const DialogueRunnerComponent* pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr )
            return;
        updateHUD( *pRunner );
        updateStage( manager, *pRunner );
        openMenu();
    }

    void CaseViewComponent::updateHUD( const DialogueRunnerComponent& runner ) const
    {
        const HUDControllerComponent* pHUD = getOwner().getComponent<HUDControllerComponent>();
        if ( pHUD == nullptr )
            return;
        const auto set = [pHUD]( const utf8* pName, string_view text )
        {
            TextWidget* pText = pHUD->findWidget<TextWidget>( hashed_string( pName ) );
            if ( pText != nullptr )
                pText->setText( text ); // 같은 글이면 위젯이 그냥 돌아온다
        };
        // 화자 · 외침은 키를 넣는다. 글 위젯이 그릴 때 풀고 텍스트 버전과 함께 캐시한다(문서의 두 칸은 현지화 칸이다).
        // 타자 글은 잘라 보여야 해 러너가 푼 글을 넣는다(입력이 바뀐 때만 다시 푼다).
        const bool bWaiting = runner.isWaiting();
        set( "Speaker", bWaiting ? string_view( runner.getCurrentSpeaker() ) : string_view{} );
        set( "Line", bWaiting ? string_view( runner.getRevealedText() ) : string_view{} );
        set( "Shout", runner.getShoutText() );
        StringBuilder<constant::buffer::kMax64> builder;
        builder.appendFormat( "%#", runner.getTrust() );
        set( "Trust", builder.toString() );
        builder.clear();
        if ( runner.countLocks() > 0 )
            builder.appendFormat( "%#", runner.countLocks() );
        set( "Locks", builder.toString() );
    }

    void CaseViewComponent::updateStage( GameObjectManager& manager, const DialogueRunnerComponent& runner )
    {
        const auto resolveObject = [&manager]( GameObjectHandle handle )
        { return handle.isValid() ? manager.resolveGameObject( handle ) : nullptr; };

        GameObject* const pLines = resolveObject( _speedLines );
        if ( pLines != nullptr && pLines->isActiveSelf() != runner.isShouting() )
            pLines->setActive( runner.isShouting() );
        for ( const CaseInspectModel& model : _models )
        {
            GameObject* pObject = resolveObject( model._object );
            if ( pObject == nullptr )
                continue;
            const bool bShown = model._evidence == runner.getInspected();
            if ( pObject->isActiveSelf() != bShown )
                pObject->setActive( bShown );
            SceneComponent* pRoot = bShown ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pRoot != nullptr )
            {
                const float32 pitch = Radians::fromDegrees( runner.getInspectPitch() ).radians();
                const float32 yaw   = Radians::fromDegrees( runner.getInspectYaw() ).radians();
                pRoot->setLocalRotation( float3( pitch, yaw, 0.0f ) );
            }
        }
        GameObject*     pWitness     = resolveObject( _witness );
        SceneComponent* pWitnessRoot = pWitness != nullptr ? pWitness->getPrimarySceneComponent() : nullptr;
        if ( pWitnessRoot != nullptr && runner.isTicShowing() != _bTwitching )
        {
            _bTwitching = runner.isTicShowing();
            if ( _bTwitching )
            {
                _witnessBaseRotation = pWitnessRoot->getLocalRotation();
                const float32 roll   = Radians::fromDegrees( CaseViewComponentInternal::kTwitchRoll ).radians();
                pWitnessRoot->setLocalRotation( _witnessBaseRotation + float3( 0.0f, 0.0f, roll ) );
            }
            else
            {
                pWitnessRoot->setLocalRotation( _witnessBaseRotation );
            }
        }
        GameObject*      pCameraObject = resolveObject( _camera );
        CameraComponent* pCamera       = pCameraObject != nullptr ? pCameraObject->getComponent<CameraComponent>() : nullptr;
        if ( pCamera == nullptr || runner.isPerceiving() == isZoomed() )
            return;
        if ( runner.isPerceiving() )
        {
            _baseOrthoHeight = pCamera->getOrthoHeight();
            pCamera->setOrthoHeight( _baseOrthoHeight * _perceiveZoom );
        }
        else
        {
            pCamera->setOrthoHeight( _baseOrthoHeight );
            _baseOrthoHeight = 0.0f;
        }
    }

    void CaseViewComponent::openMenu()
    {
        UISubsystem* const pUI            = game::findSubsystem<UISubsystem>();
        const bool         bNothingToOpen = _menuDocument.empty() || _bMenuFailed || _menu.find() != nullptr;
        const bool         bNoUI          = pUI == nullptr || pUI->isInitialized() == false;
        if ( bNoUI || bNothingToOpen )
            return;
        // 메뉴가 이 게임의 조작이라 닫혀도 다시 연다. 화면은 `_menu` 가 쥐고 이 컴포넌트와 함께 닫히므로 this 를 붙인다.
        const RowPanelScreen::FillRowsDelegate    source   = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &CaseViewComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate  action   = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &CaseViewComponent::handleRow, this );
        const RowPanelScreen::RowRevisionDelegate revision = SW_DELEGATE_METHOD( RowPanelScreen::RowRevisionDelegate, &CaseViewComponent::pollRevision, this );
        _menu                                              = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _menuDocument.path(), source, action, revision ) );
        _bMenuFailed                                       = _menu.isHeld() == false; // 못 연 문서를 틱마다 다시 열지 않는다(오류는 연 쪽이 남겼다)
    }

    void CaseViewComponent::populateRows( vector<PanelRow>& outRows )
    {
        using Internal = CaseViewComponentInternal;
        outRows.clear();
        const DialogueRunnerComponent* pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr )
            return;
        if ( _page == CaseViewPage::Actions )
        {
            populateActionRows( *pRunner, outRows );
            return;
        }
        if ( _page == CaseViewPage::Record )
        {
            populateRecordRows( *pRunner, outRows );
            return;
        }
        Internal::addRow( outRows, SW_LOCKEYREF( "Case", "Back" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, openPage ), hashed_string( "Actions" ) );
        for ( const DialogueRunnerLine& line : pRunner->getRecord().getBacklog() )
        {
            Internal::addRow( outRows, Internal::join( Internal::resolve( line._speaker ), Internal::resolve( line._text ) ) );
        }
    }

    void CaseViewComponent::populateActionRows( const DialogueRunnerComponent& runner, vector<PanelRow>& outRows ) const
    {
        using Internal                  = CaseViewComponentInternal;
        const DialogueRunnerState state = runner.getState();
        const vector<ClueEntry>&  clues = runner.getRecord().getEvidence().getClues();
        Internal::addRow( outRows, SW_LOCKEYREF( "Case", "CourtRecord" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, openPage ), hashed_string( "Record" ) );
        Internal::addRow( outRows, SW_LOCKEYREF( "Case", "Log" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, openPage ), hashed_string( "Log" ) );

        if ( state == DialogueRunnerState::WaitingForChoice )
        {
            const vector<string>& choices = runner.getCurrentChoices();
            for ( size_t index = 0; index < choices.size(); ++index )
            {
                Internal::addRow( outRows, Internal::resolve( choices[index] ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, choose ), hashed_string{}, static_cast<int32>( index ) );
            }
            return;
        }
        if ( state == DialogueRunnerState::ShowingDialogue )
        {
            Internal::addRow( outRows, SW_LOCKEYREF( "Case", "Next" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, confirm ) );
            Internal::addRow( outRows, SW_LOCKEYREF( "Case", "Auto" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, setMode ), hashed_string( "Auto" ) );
            Internal::addRow( outRows, SW_LOCKEYREF( "Case", "SkipRead" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, setMode ), hashed_string( "Skip" ) );
            const DialogueAssetNode* pNode = runner.getGraph().findNode( runner.getCurrentNodeID() );
            if ( pNode == nullptr || pNode->_type != DialogueAssetNodeType::Statement )
                return;
            Internal::addRow( outRows, SW_LOCKEYREF( "Case", "Press" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, press ) );
            Internal::addRow( outRows, SW_LOCKEYREF( "Case", "PreviousStatement" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, rewind ) );
            Internal::addRow( outRows, SW_LOCKEYREF( "Case", "HoldForComparison" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, mark ) );
            Internal::addRow( outRows, SW_LOCKEYREF( "Case", "Compare" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, contrast ) );
            if ( pNode->_tellTo > pNode->_tellFrom )
            {
                Internal::addRow( outRows, SW_LOCKEYREF( "Case", "WatchForTic" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, perceive ) );
                Internal::addRow( outRows, SW_LOCKEYREF( "Case", "CatchTic" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, catchTic ) );
            }
            for ( const ClueEntry& clue : clues )
            {
                Internal::addRow( outRows, SW_LOCALIZED_MESSAGE( "Case", "Present" ).addText( "name", Internal::getEvidenceName( runner, clue._id ) ).str(), SW_FUNCTION_NAME_TEXT( CaseViewComponent, present ), clue._id );
            }
            return;
        }

        const ForensicComponent* pForensic = getOwner().getComponent<ForensicComponent>();
        if ( const ForensicTest* pTest = pForensic != nullptr ? pForensic->findActive() : nullptr )
        {
            Internal::addRow( outRows, Internal::resolve( pTest->_name ) );
            for ( int32 cell = 0; cell < pTest->_width * pTest->_height; ++cell )
            {
                // 칸 줄: 도구 이름(열거자의 보일 글)과 칸 자리. 드러난 칸은 표가 붙은 글이다.
                LocalizedMessage label = VectorUtil::contains( pForensic->getRevealed(), cell ) ? SW_LOCALIZED_MESSAGE( "Case", "ForensicCellShown" ) : SW_LOCALIZED_MESSAGE( "Case", "ForensicCell" );
                label.addKey( "kind", LocalizedText::makeEnumKey( pTest->_type ) ).addInteger( "x", cell % pTest->_width ).addInteger( "y", cell / pTest->_width );
                Internal::addRow( outRows, label.str(), SW_FUNCTION_NAME_TEXT( CaseViewComponent, applyTest ), hashed_string{}, cell );
            }
            for ( const hashed_string& candidate : pTest->_candidates )
            {
                Internal::addRow( outRows, SW_LOCALIZED_MESSAGE( "Case", "Match" ).addText( "name", candidate.c_str() ).str(), SW_FUNCTION_NAME_TEXT( CaseViewComponent, matchTest ), candidate );
            }
        }
        const InvestigationComponent* pInvestigation = getOwner().getComponent<InvestigationComponent>();
        if ( pInvestigation != nullptr )
        {
            for ( const InvestigationLocation& location : pInvestigation->_locations )
            {
                if ( location._id != pInvestigation->getLocation() )
                    Internal::addRow( outRows, SW_LOCALIZED_MESSAGE( "Case", "GoTo" ).addText( "name", Internal::resolve( location._name ) ).str(), SW_FUNCTION_NAME_TEXT( CaseViewComponent, move ), location._id );
            }
            vector<const InvestigationSpot*> spots;
            pInvestigation->collectOpenSpots( spots );
            for ( const InvestigationSpot* pSpot : spots )
            {
                const string     name    = Internal::resolve( pSpot->_name );
                LocalizedMessage examine = pInvestigation->isExamined( pSpot->_id ) ? SW_LOCALIZED_MESSAGE( "Case", "ExamineDone" ) : SW_LOCALIZED_MESSAGE( "Case", "Examine" );
                Internal::addRow( outRows, examine.addText( "name", name ).str(), SW_FUNCTION_NAME_TEXT( CaseViewComponent, examine ), pSpot->_id );
                const bool bPerson = VectorUtil::findBy<&InvestigationReaction::_spot>( pInvestigation->_reactions, pSpot->_id ) != nullptr;
                for ( size_t index = 0; bPerson && index < clues.size(); ++index )
                {
                    const string label = SW_LOCALIZED_MESSAGE( "Case", "Show" ).addText( "spot", name ).addText( "evidence", Internal::getEvidenceName( runner, clues[index]._id ) ).str();
                    Internal::addRow( outRows, label, SW_FUNCTION_NAME_TEXT( CaseViewComponent, showClue ), pSpot->_id, static_cast<int32>( index ) );
                }
            }
            for ( const InvestigationDeduction& logic : pInvestigation->_logics )
            {
                const optional<size_t> second = VectorUtil::findIndexBy<&ClueEntry::_id>( clues, logic._second );
                if ( second.has_value() && runner.getRecord().getEvidence().hasClue( logic._first ) )
                {
                    const string label = SW_LOCALIZED_MESSAGE( "Case", "Connect" ).addText( "first", Internal::getEvidenceName( runner, logic._first ) ).addText( "second", Internal::getEvidenceName( runner, logic._second ) ).str();
                    Internal::addRow( outRows, label, SW_FUNCTION_NAME_TEXT( CaseViewComponent, connectClue ), logic._first, static_cast<int32>( *second ) );
                }
            }
        }
        if ( pForensic != nullptr )
        {
            for ( const ForensicTest& test : pForensic->_tests )
            {
                if ( pForensic->isSolved( test._id ) == false )
                    Internal::addRow( outRows, SW_LOCALIZED_MESSAGE( "Case", "Analyze" ).addText( "name", Internal::resolve( test._name ) ).str(), SW_FUNCTION_NAME_TEXT( CaseViewComponent, beginTest ), test._id );
            }
        }
    }

    void CaseViewComponent::populateRecordRows( const DialogueRunnerComponent& runner, vector<PanelRow>& outRows ) const
    {
        using Internal = CaseViewComponentInternal;
        Internal::addRow( outRows, SW_LOCKEYREF( "Case", "Back" ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, openPage ), hashed_string( "Actions" ) );
        for ( const ClueEntry& clue : runner.getRecord().getEvidence().getClues() )
        {
            const DialogueRecordItem* pEvidence = runner.getGraph().findRecordItem( clue._id );
            if ( pEvidence == nullptr )
                continue;
            Internal::addRow( outRows, Internal::resolve( pEvidence->_name ) );
            if ( static_cast<size_t>( clue._revision ) < pEvidence->_descriptions.size() )
                Internal::addRow( outRows, Internal::resolve( pEvidence->_descriptions[static_cast<size_t>( clue._revision )] ) );
            const bool bModel = VectorUtil::findBy<&CaseInspectModel::_evidence>( _models, clue._id ) != nullptr;
            if ( bModel == false )
                continue;
            Internal::addRow( outRows, Internal::makeSubRow( SW_LOCKEYREF( "Case", "ExamineIn3D" ) ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, inspect ), clue._id );
            if ( clue._id != runner.getInspected() )
                continue;
            Internal::addRow( outRows, Internal::makeSubRow( SW_LOCKEYREF( "Case", "TurnSideways" ) ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, rotate ), clue._id, 0 );
            Internal::addRow( outRows, Internal::makeSubRow( SW_LOCKEYREF( "Case", "Tilt" ) ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, rotate ), clue._id, 1 );
            Internal::addRow( outRows, Internal::makeSubRow( SW_LOCKEYREF( "Case", "LookCloser" ) ), SW_FUNCTION_NAME_TEXT( CaseViewComponent, look ), clue._id );
        }
    }

    void CaseViewComponent::handleRow( int32 row )
    {
        (void)pickRow( row ); // 거절된 까닭은 다시 만든 줄과 HUD 가 보여 준다
    }

    uint64 CaseViewComponent::pollRevision()
    {
        const DialogueRunnerComponent* pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr )
            return 0;
        Hasher     hasher;
        const auto fold = [&hasher]( uint64 value )
        { hasher.add( value ); };
        fold( static_cast<uint64>( _page ) );
        fold( static_cast<uint64>( pRunner->getState() ) );
        fold( pRunner->getCurrentNodeID() );
        fold( pRunner->getRecord().getBacklog().size() );
        fold( pRunner->getInspected().empty() ? 0 : 1 );
        for ( const ClueEntry& clue : pRunner->getRecord().getEvidence().getClues() )
        {
            fold( static_cast<uint64>( clue._revision ) + 1 );
        }
        if ( const InvestigationComponent* pInvestigation = getOwner().getComponent<InvestigationComponent>() )
        {
            fold( pInvestigation->countRemaining() );
            for ( size_t index = 0; index < pInvestigation->_locations.size(); ++index )
            {
                fold( pInvestigation->_locations[index]._id == pInvestigation->getLocation() ? index + 1 : 0 );
            }
        }
        if ( const ForensicComponent* pForensic = getOwner().getComponent<ForensicComponent>() )
        {
            fold( pForensic->countShown() );
            fold( static_cast<uint64>( pForensic->getUses() ) );
            fold( pForensic->findActive() != nullptr ? 1 : 0 );
        }
        return hasher.finish();
    }
} // namespace sw

/**
 * @file TrainingPanelComponent.cpp
 * @brief 조작 캐릭터의 수련 화면을 여는 클라이언트 컴포넌트입니다. 시작 · 비용 · 피로 · 시험 규칙은 같은 오브젝트의 `TrainingComponent` 가 판정합니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/TrainingComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /**
     * @class TrainingPanelComponent
     * @brief 머리 줄(승급 · 피로 · 진행) 아래에 과정마다 시작 줄과(시험 표적이 있으면) 측정 기록 줄, 반복 전환 줄, 그만두기 줄을 보입니다.
     *        시작할 수 없는 과정은 까닭(`TrainingResult`)을 적고 끕니다.
     */
    REFLECT( Category = "UI", DisplayName = "Training Panel", Tooltip = "Opens the training screen of the character on this object" )
    class TrainingPanelComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TrainingPanelComponent );

        explicit TrainingPanelComponent( GameObject& owner );
        ~TrainingPanelComponent() override;

        void onEndPlay() override;

        /** @brief 수련 화면을 엽니다. 이미 열렸거나 수련 컴포넌트가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool openTraining();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool pickTrainingRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "Training.Open", Tooltip = "Whether the training screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // @p id 는 훈련 id 다. 규칙이 거절하면 false 다.
        FUNCTION( Category = "Training Row", Tooltip = "Start the drill id" )
        bool startDrill( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Training Row", Tooltip = "Turn the idle repeat of drills on or off" )
        bool toggleRepeat( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Training Row", Tooltip = "Cancel the running drill" )
        bool cancelDrill( const hashed_string& id, int32 argument );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
    };

    TrainingPanelComponent::TrainingPanelComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
    {
        setCanEverTick( false );
    }

    TrainingPanelComponent::~TrainingPanelComponent() = default;

    void TrainingPanelComponent::onEndPlay()
    {
        _screen.reset();
        Component::onEndPlay();
    }

    bool TrainingPanelComponent::openTraining()
    {
        UISubsystem* const pUI      = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        const bool         bCanOpen = pUI != nullptr && getOwner().getComponent<TrainingComponent>() != nullptr;
        if ( bCanOpen == false || isScreenOpen() )
            return false;
        _screen = RowPanelScreen::openOwned<&TrainingPanelComponent::populateRows>( *pUI, _panelDocument.path(), *this );
        return _screen.isHeld();
    }

    void TrainingPanelComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        TrainingComponent* const pTraining = getOwner().getComponent<TrainingComponent>();
        if ( pTraining == nullptr )
            return;

        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 수련 과정은 데이터의 id 그대로다.
        vector<string> listStatus;
        listStatus.push_back( SW_LOCALIZED_MESSAGE( "Training", "Status" ).addInteger( "rank", pTraining->getRank() ).addInteger( "fatigue", pTraining->getFatigue() ).addInteger( "max", TrainingComponent::kMaxFatigue ).str() );
        if ( pTraining->isTraining() )
        {
            listStatus.push_back( SW_LOCALIZED_MESSAGE( "Training", "Active" )
                                      .addText( "drill", pTraining->getActiveDrill().c_str() )
                                      .addInteger( "seconds", static_cast<int32>( MathUtil::ceil( pTraining->computeRemainingSeconds() ) ) )
                                      .str() );
        }
        if ( pTraining->getOfflineCompletedCount() > 0 )
            listStatus.push_back( SW_LOCALIZED_MESSAGE( "Training", "Offline" ).addInteger( "count", pTraining->getOfflineCompletedCount() ).str() );
        outListRow.push_back( PanelRow{ LocalizedMessage::join( "   ", listStatus ) } );

        const GameObjectManager* const pManager = findManager();
        for ( const TrainingDrillDef& drill : pTraining->getDrills() )
        {
            const TrainingResult result = pTraining->evaluateStart( drill._id );
            LocalizedMessage     label  = result == TrainingResult::Started ? SW_LOCALIZED_MESSAGE( "Training", "Drill" ) : SW_LOCALIZED_MESSAGE( "Training", "DrillRefused" );
            label.addText( "drill", drill._id.c_str() ).addInteger( "cost", drill._cost ).addInteger( "fatigue", drill._fatigue ).addInteger( "seconds", static_cast<int32>( drill._duration.toSecondsFloat32() ) );
            if ( result != TrainingResult::Started )
                label.addKey( "reason", LocalizedText::makeEnumKey( result ) );
            outListRow.push_back( PanelRow{ label.str(), drill._id, hashed_string( SW_FUNCTION_NAME_TEXT( TrainingPanelComponent, startDrill ) ), 0, result == TrainingResult::Started } );

            const GameObject* const             pDummyObject = pManager != nullptr && drill._trialDummy.empty() == false ? pManager->findGameObjectByName( drill._trialDummy ) : nullptr;
            const TrainingDummyComponent* const pDummy       = pDummyObject != nullptr ? pDummyObject->getComponent<TrainingDummyComponent>() : nullptr;
            if ( pDummy == nullptr )
                continue;
            // 콤보 연습 기록(격투 게임 훈련 모드의 표시)
            outListRow.push_back( PanelRow{ SW_LOCALIZED_MESSAGE( "Training", "Record" )
                                                .addInteger( "hits", pDummy->getHitCount() )
                                                .addInteger( "combo", pDummy->getBestCombo() )
                                                .addInteger( "damage", static_cast<int32>( pDummy->getTotalDamage() ) )
                                                .addInteger( "dps", static_cast<int32>( pDummy->computeDamagePerSecond() ) )
                                                .str() } );
        }
        outListRow.push_back( PanelRow{ string( pTraining->isDrillRepeating() ? SW_LOCKEYREF( "Training", "RepeatOn" ) : SW_LOCKEYREF( "Training", "RepeatOff" ) ), hashed_string{}, hashed_string( SW_FUNCTION_NAME_TEXT( TrainingPanelComponent, toggleRepeat ) ) } );
        outListRow.push_back( PanelRow{ string( SW_LOCKEYREF( "Training", "Cancel" ) ), hashed_string{}, hashed_string( SW_FUNCTION_NAME_TEXT( TrainingPanelComponent, cancelDrill ) ), 0, pTraining->isTraining() } );
    }

    bool TrainingPanelComponent::pickTrainingRow( int32 row )
    {
        return RowPanelScreen::pressRow<&TrainingPanelComponent::populateRows>( *this, row );
    }

    bool TrainingPanelComponent::startDrill( const hashed_string& id, int32 /*argument*/ )
    {
        TrainingComponent* const pTraining = getOwner().getComponent<TrainingComponent>();
        return pTraining != nullptr && pTraining->start( id ) == TrainingResult::Started;
    }

    bool TrainingPanelComponent::toggleRepeat( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        TrainingComponent* const pTraining = getOwner().getComponent<TrainingComponent>();
        if ( pTraining == nullptr )
            return false;
        pTraining->setDrillRepeat( pTraining->isDrillRepeating() == false );
        return true;
    }

    bool TrainingPanelComponent::cancelDrill( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        TrainingComponent* const pTraining = getOwner().getComponent<TrainingComponent>();
        return pTraining != nullptr && pTraining->cancel();
    }
} // namespace sw

#include "TrainingPanelComponent.cpp.gen.inl"

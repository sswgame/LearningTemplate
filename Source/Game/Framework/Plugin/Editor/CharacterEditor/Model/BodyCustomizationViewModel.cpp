#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodyCustomizationViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/World/Character/Fit/BodyShapeSet.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/AppearanceEditModel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodyDataEditModel.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearancePartDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterBodyProfileCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/ItemVisualCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterBodyDynamicsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kBodyCustomizationViewModelField{};
        template <>
        constexpr PrivateField<&CharacterBodyDynamicsComponent::_footLift> kBodyCustomizationViewModelField<struct FootLift>{};
        template <>
        constexpr PrivateField<&CharacterBodyDynamicsComponent::_pupilSize> kBodyCustomizationViewModelField<struct PupilSize>{};
        template <>
        constexpr PrivateField<&CharacterBodyDynamicsComponent::_eyeLuminance> kBodyCustomizationViewModelField<struct EyeLuminance>{};

        struct BodyCustomizationViewModelInternal
        {
            static void gatherChannels( const ResolvedAppearance& resolved, BodyCustomizationViewState& outState )
            {
                const ResolvedPart* pBody = nullptr;
                for ( const ResolvedPart& part : resolved._listPart )
                {
                    if ( part._owner.empty() && part._bodyShapes.empty() == false )
                        pBody = &part;
                }
                if ( pBody != nullptr )
                    outState._bodyShapes = pBody->_bodyShapes;
                const shared_ptr<const BodyShapeSet> shapes = pBody != nullptr ? SharedAssetCache<BodyShapeSet>::load( pBody->_bodyShapes.view() ).snapshot() : nullptr;
                for ( const ResolvedAppearance::ResolvedBoneProportion& proportion : resolved._listBoneProportion )
                {
                    if ( proportion._owner.empty() == false )
                        continue;
                    BodyCustomizationViewState::ChannelRow row;
                    row._channel = proportion._name;
                    row._value   = proportion._value;
                    if ( shapes != nullptr && shapes->findAxis( proportion._name ) != nullptr )
                        row._mapping = BodyChannelMapping::Mapped;
                    else if ( shapes != nullptr && shapes->isUnsupported( proportion._name ) )
                        row._mapping = BodyChannelMapping::Unsupported;
                    else
                        row._mapping = BodyChannelMapping::Missing;
                    outState._listChannel.push_back( row );
                }
            }

            static void gatherSections( const AppearanceDatabase& database, const ResolvedAppearance& resolved, BodyCustomizationViewState& outState )
            {
                for ( const ResolvedPart& part : resolved._listPart )
                {
                    const ItemVisualDef*     pVisual = database.getVisuals().findVisual( part._visualID );
                    const AppearancePartDef* pPart   = pVisual != nullptr ? pVisual->findPart( part._partName ) : nullptr;
                    if ( pPart == nullptr )
                        continue;
                    for ( const AppearanceSectionDef& section : pPart->_listSection )
                    {
                        BodyCustomizationViewState::SectionRow row;
                        row._owner    = part._owner;
                        row._visual   = part._visualID;
                        row._part     = part._partName;
                        row._section  = section._name;
                        row._alias    = section._alias;
                        row._bDyeable = section._bDyeable ? SW_TRUE : SW_FALSE;
                        StringUtil::appendJoined( row._groups, section._listGroup, ", ", []( const hashed_string& group )
                        { return group.c_str(); } );
                        for ( const ResolvedAppearance::MaterialValue& value : resolved._listMaterialValue )
                        {
                            const bool bThisSection = value._owner == part._owner && value._section == section._name && value._target == ResolvedMaterialTarget::DyeChannel;
                            row._dyeCount += bThisSection ? 1u : 0u;
                        }
                        outState._listSection.push_back( row );
                    }
                }
            }

            /** @brief @p body 의 수 감시 값 @p name 입니다. 개발 기능 DLL(GameFrameworkDev)이 내려가 있거나 값이 없으면 0 입니다. 계산은 그 DLL 의 짝 클래스에만 있고, 확장은 그 DLL 을 링크하지 않는다. */
            static float32 readWatch( const GameObject& body, string_view name )
            {
                const AutomationWatchRegistration* const pWatch   = AutomationWatchRegistry::find( name );
                const GameObjectManager* const           pManager = body.getManager();
                if ( pWatch == nullptr || pManager == nullptr )
                    return 0.0f;
                AutomationWatchValue value;
                const bool           bRead = AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::makeForObject( *pManager, body ), value );
                return bRead ? static_cast<float32>( value._number ) : 0.0f;
            }
            static CharacterBodyDynamicsComponent* findDynamics( GameObject* pBody ) { return pBody != nullptr ? pBody->getComponent<CharacterBodyDynamicsComponent>() : nullptr; }

            /** @brief 구간을 고르는 드라이브(include · exclude 를 적었거나 염색)를 모읍니다 — 강조 콤보의 항목이다. @p highlightDrive 번째 줄의 정의를 돌려줍니다(없으면 nullptr). */
            static const CustomizationDriveDef* collectDrives( const AppearanceDatabase& database, uint32 highlightDrive, BodyCustomizationViewState& outState )
            {
                const CustomizationDriveDef* pHighlight = nullptr;
                for ( const CustomizationSchemaDef& schema : database.getSchemas().getSchemas() )
                {
                    for ( const CustomizationParamDef& param : schema._listParameter )
                    {
                        for ( uint32 drive = 0; drive < static_cast<uint32>( param._listDrive.size() ); ++drive )
                        {
                            const CustomizationDriveDef& def = param._listDrive[drive];
                            if ( def.isSectionTargeted() == false && def._type != CustomizationDriveType::DyeChannel )
                                continue;
                            BodyCustomizationViewState::DriveRow row;
                            row._parameter = param._name;
                            row._drive     = drive;
                            StringBuilder<constant::buffer::kMax128> label;
                            label.appendFormat( "%# / %#", param._name.c_str(), def._target.c_str() );
                            row._label = label.toString();
                            if ( outState._listDrive.size() == highlightDrive )
                                pHighlight = &def;
                            outState._listDrive.push_back( std::move( row ) );
                        }
                    }
                }
                return pHighlight;
            }

            /** @brief 드라이브가 고르는 구간 줄에 강조를 켭니다. 주인이 빈 드라이브는 몸(주인 없는) 부품의 구간, 아니면 그 주인의 구간이다. */
            static void markHighlighted( const AppearanceDatabase& database, const CustomizationDriveDef& drive, BodyCustomizationViewState& inoutState )
            {
                for ( BodyCustomizationViewState::SectionRow& row : inoutState._listSection )
                {
                    const ItemVisualDef*        pVisual  = database.getVisuals().findVisual( row._visual );
                    const AppearancePartDef*    pPart    = pVisual != nullptr ? pVisual->findPart( row._part ) : nullptr;
                    const AppearanceSectionDef* pSection = pPart != nullptr ? pPart->findSection( row._section ) : nullptr;
                    const bool                  bOwner   = row._owner == drive._owner;
                    row._bHighlighted                    = pSection != nullptr && bOwner && drive.isDrivenSection( *pSection ) ? SW_TRUE : SW_FALSE;
                }
            }

            static string formatFloat( float32 value )
            {
                StringBuilder<constant::buffer::kMax64> textBuilder;
                textBuilder.appendFormat( "%#", value );
                return textBuilder.toString();
            }

            /** @brief 원소 @p pElement 를 속성으로 가르는 경로 한 칸입니다. 가르는 속성 이름은 런타임 칸 @p pKey 에서 얻는다. */
            template <typename TDef, typename TField>
            static BodyDataEditModel::ElementKey makeKey( const utf8* pElement, TField TDef::* pKey, const hashed_string& value )
            {
                return BodyDataEditModel::ElementKey{ pElement, XMLFields::getFieldAttributeName( pKey ), string( value.c_str() ) };
            }

            static vector<BodyDataEditModel::ElementKey> makeProfilePath( const hashed_string& profile )
            {
                return vector<BodyDataEditModel::ElementKey>{ makeKey( "BodyProfile", &CharacterBodyProfileDef::_id, profile ) };
            }

            static vector<BodyDataEditModel::ElementKey> makeSectionPath( const BodyCustomizationViewState::SectionRow& row )
            {
                return vector<BodyDataEditModel::ElementKey>{ makeKey( "ItemVisual", &ItemVisualDef::_id, row._visual ), makeKey( "Part", &AppearancePartDef::_name, row._part ),
                                                              makeKey( "Section", &AppearanceSectionDef::_name, row._section ) };
            }
        };
    } // namespace

    void BodyCustomizationViewModel::gather( const AppearanceEditModel& model, const AppearanceDatabase& database, const GameObject* pBody, uint32 highlightDrive,
                                             BodyCustomizationViewState& outState )
    {
        outState.reset();
        const AppearanceSelection& selection = model.getSelection();
        for ( const AppearanceSlotRequest& request : selection._listSlot )
        {
            outState._listSlot.push_back( BodyCustomizationViewState::SlotRow{ request._slot, request._itemID, request._bHiddenByPlayer } );
        }
        for ( const SkinLayerValue& value : selection._listSkinLayer )
        {
            BodyCustomizationViewState::LayerRow row;
            row._value               = value;
            const SkinLayerDef* pDef = database.getSkinLayers().findLayer( value._layer );
            if ( pDef != nullptr )
            {
                row._category                                       = pDef->_category;
                row._smearResistance                                = pDef->_smearResistance;
                row._bPlaceable                                     = pDef->_bPlaceable ? SW_TRUE : SW_FALSE;
                const CustomizationSchemaCatalog::Palette* pPalette = pDef->_palette.empty() ? nullptr : database.getSchemas().findPalette( pDef->_palette );
                if ( pPalette != nullptr )
                    row._listSwatch = pPalette->_listSwatch;
            }
            outState._listLayer.push_back( row );
        }
        for ( const SkinLayerDef& def : database.getSkinLayers().getLayers() )
        {
            outState._listAvailableLayer.push_back( def._id );
        }

        const CharacterAppearanceComponent* pAppearance = pBody != nullptr ? pBody->getComponent<CharacterAppearanceComponent>() : nullptr;
        if ( pAppearance == nullptr )
            return;
        outState._bHasBody                 = SW_TRUE;
        const ResolvedAppearance& resolved = pAppearance->getResolvedAppearance();
        outState._bodyProfile              = resolved._bodyProfile;
        BodyCustomizationViewModelInternal::gatherChannels( resolved, outState );
        BodyCustomizationViewModelInternal::gatherSections( database, resolved, outState );
        const CustomizationDriveDef* pHighlight = BodyCustomizationViewModelInternal::collectDrives( database, highlightDrive, outState );
        if ( pHighlight != nullptr )
            BodyCustomizationViewModelInternal::markHighlighted( database, *pHighlight, outState );
        const CharacterBodyProfileDef* pProfile = database.getBodyProfiles().findProfile( resolved._bodyProfile );
        if ( pProfile != nullptr )
        {
            outState._wrinkleIntensity = pProfile->_wrinkleIntensity;
            for ( const RigJiggleGroupParams& jiggle : pProfile->_listJiggle )
            {
                outState._listJiggle.push_back( BodyCustomizationViewState::JiggleRow{ jiggle } );
            }
            for ( const WrinkleRegionDef& wrinkle : pProfile->_listWrinkle )
            {
                outState._listWrinkle.push_back( BodyCustomizationViewState::WrinkleRow{ wrinkle } );
            }
            for ( const BodyFluidDef& fluid : pProfile->_listFluid )
            {
                outState._listFluid.push_back( BodyCustomizationViewState::FluidRow{ fluid._name, fluid._listPathPoint, fluid._ratePerSecond, fluid._speed, fluid._radius } );
                VectorUtil::addUnique( outState._listFluidTrigger, fluid._trigger );
            }
            for ( const BodyActionScaleDef& action : pProfile->_listActionScale )
            {
                const bool bActive = pBody->getTags().hasTag( action._tag, TagMatch::Exact );
                outState._listAction.push_back( BodyCustomizationViewState::ActionRow{ hashed_string( action._tag.getString() ), action._scale, static_cast<uint8>( bActive ? SW_TRUE : SW_FALSE ) } );
            }
        }
        const CharacterBodyDynamicsComponent* pDynamics = pBody->getComponent<CharacterBodyDynamicsComponent>();
        if ( pDynamics == nullptr )
            return;
        outState._bHasDynamics       = SW_TRUE;
        outState._footLift           = kBodyCustomizationViewModelField<FootLift>.read( *pDynamics );
        outState._pupilSize          = kBodyCustomizationViewModelField<PupilSize>.read( *pDynamics );
        outState._eyeLuminance       = kBodyCustomizationViewModelField<EyeLuminance>.read( *pDynamics );
        outState._jiggleDisplacement = BodyCustomizationViewModelInternal::readWatch( *pBody, "Body.JiggleDisplacement" );
        outState._fluidWetness       = BodyCustomizationViewModelInternal::readWatch( *pBody, "Body.FluidWetness" );
        outState._smearDilution      = BodyCustomizationViewModelInternal::readWatch( *pBody, "Body.SmearDilution" );
    }

    bool BodyCustomizationViewModel::addSkinLayer( AppearanceEditModel& model, const AppearanceDatabase& database, const hashed_string& layer )
    {
        const SkinLayerDef* pDef = database.getSkinLayers().findLayer( layer );
        return pDef != nullptr && model.addSkinLayer( layer, pDef->_defaultColor, pDef->_defaultOpacity );
    }

    bool BodyCustomizationViewModel::setAxisValue( BodyDataEditModel& shapes, const hashed_string& channel, const utf8* pAttribute, float32 value )
    {
        const BodyDataEditModel::ElementKey arrPath[] = { BodyCustomizationViewModelInternal::makeKey( "Axis", &BodyShapeAxis::_name, channel ) };
        return shapes.setAttribute( arrPath, pAttribute, BodyCustomizationViewModelInternal::formatFloat( value ) );
    }

    bool BodyCustomizationViewModel::addAxis( BodyDataEditModel& shapes, const hashed_string& channel )
    {
        using Internal                                  = BodyCustomizationViewModelInternal;
        const BodyDataEditModel::ElementKey arrPath[]   = { Internal::makeKey( "Axis", &BodyShapeAxis::_name, channel ) };
        const string                        minName     = XMLFields::getFieldAttributeName( &BodyShapeAxis::_min );
        const string                        maxName     = XMLFields::getFieldAttributeName( &BodyShapeAxis::_max );
        const string                        defaultName = XMLFields::getFieldAttributeName( &BodyShapeAxis::_default );
        const BodyDataEditModel::Attribute  arrValue[]  = {
            BodyDataEditModel::Attribute{    minName.c_str(), Internal::formatFloat( kNewAxisMin )},
            BodyDataEditModel::Attribute{    maxName.c_str(), Internal::formatFloat( kNewAxisMax )},
            BodyDataEditModel::Attribute{defaultName.c_str(),        Internal::formatFloat( 0.0f )}
        };
        return shapes.setAttributes( arrPath, arrValue );
    }

    bool BodyCustomizationViewModel::declareUnsupported( BodyDataEditModel& shapes, const hashed_string& channel )
    {
        const BodyDataEditModel::ElementKey arrPath[] = { BodyCustomizationViewModelInternal::makeKey( "Unsupported", &BodyShapeUnsupportedDef::_name, channel ) };
        return shapes.ensureElement( arrPath );
    }

    bool BodyCustomizationViewModel::setJiggleValue( BodyDataEditModel& profiles, const hashed_string& profile, const hashed_string& group, const utf8* pAttribute, float32 value )
    {
        vector<BodyDataEditModel::ElementKey> listPath = BodyCustomizationViewModelInternal::makeProfilePath( profile );
        listPath.push_back( BodyCustomizationViewModelInternal::makeKey( "Jiggle", &RigJiggleGroupParams::_group, group ) );
        return profiles.setAttribute( listPath, pAttribute, BodyCustomizationViewModelInternal::formatFloat( value ) );
    }

    bool BodyCustomizationViewModel::setWrinkleIntensity( BodyDataEditModel& profiles, const hashed_string& profile, float32 value )
    {
        const string name = XMLFields::getFieldAttributeName( &CharacterBodyProfileDef::_wrinkleIntensity );
        return profiles.setAttribute( BodyCustomizationViewModelInternal::makeProfilePath( profile ), name.c_str(), BodyCustomizationViewModelInternal::formatFloat( value ) );
    }

    bool BodyCustomizationViewModel::setWrinkleMask( BodyDataEditModel& profiles, const hashed_string& profile, const hashed_string& region, uint32 mask )
    {
        vector<BodyDataEditModel::ElementKey> listPath = BodyCustomizationViewModelInternal::makeProfilePath( profile );
        listPath.push_back( BodyCustomizationViewModelInternal::makeKey( "Wrinkle", &WrinkleRegionDef::_region, region ) );
        return profiles.setAttribute( listPath, XMLFields::getFieldAttributeName( &WrinkleRegionDef::_mask ).c_str(), to_string( static_cast<int32>( mask ) ) );
    }

    bool BodyCustomizationViewModel::setWrinkleWeight( BodyDataEditModel& profiles, const hashed_string& profile, const hashed_string& region, const hashed_string& expression, float32 weight )
    {
        vector<BodyDataEditModel::ElementKey> listPath = BodyCustomizationViewModelInternal::makeProfilePath( profile );
        listPath.push_back( BodyCustomizationViewModelInternal::makeKey( "Wrinkle", &WrinkleRegionDef::_region, region ) );
        listPath.push_back( BodyCustomizationViewModelInternal::makeKey( "Source", &WrinkleSourceDef::_expression, expression ) );
        return profiles.setAttribute( listPath, XMLFields::getFieldAttributeName( &WrinkleSourceDef::_weight ).c_str(), BodyCustomizationViewModelInternal::formatFloat( weight ) );
    }

    bool BodyCustomizationViewModel::setFluidPath( BodyDataEditModel& profiles, const hashed_string& profile, const hashed_string& fluid, vector_reference<const float2> listPoint )
    {
        if ( listPoint.size() < 2 )
            return false; // 경로는 점 둘 이상이다(읽기가 거절한다)
        StringBuilder<constant::buffer::kMax1024> text;
        for ( const float2& point : listPoint )
        {
            text.appendFormat( "%#%# %#", text.size() == 0 ? "" : "; ", point._x, point._y );
        }
        vector<BodyDataEditModel::ElementKey> listPath = BodyCustomizationViewModelInternal::makeProfilePath( profile );
        listPath.push_back( BodyCustomizationViewModelInternal::makeKey( "Fluid", &BodyFluidDef::_name, fluid ) );
        return profiles.setAttribute( listPath, XMLFields::getFieldAttributeName( &BodyFluidDef::_listPathPoint ).c_str(), text.view() );
    }

    bool BodyCustomizationViewModel::setFluidValue( BodyDataEditModel& profiles, const hashed_string& profile, const hashed_string& fluid, const utf8* pAttribute, float32 value )
    {
        vector<BodyDataEditModel::ElementKey> listPath = BodyCustomizationViewModelInternal::makeProfilePath( profile );
        listPath.push_back( BodyCustomizationViewModelInternal::makeKey( "Fluid", &BodyFluidDef::_name, fluid ) );
        return profiles.setAttribute( listPath, pAttribute, BodyCustomizationViewModelInternal::formatFloat( value ) );
    }

    bool BodyCustomizationViewModel::setSectionAlias( BodyDataEditModel& visuals, const BodyCustomizationViewState::SectionRow& row, string_view alias )
    {
        return visuals.setAttribute( BodyCustomizationViewModelInternal::makeSectionPath( row ), XMLFields::getFieldAttributeName( &AppearanceSectionDef::_alias ).c_str(), alias );
    }

    bool BodyCustomizationViewModel::setSectionGroups( BodyDataEditModel& visuals, const BodyCustomizationViewState::SectionRow& row, string_view groups )
    {
        return visuals.setAttribute( BodyCustomizationViewModelInternal::makeSectionPath( row ), XMLFields::getFieldAttributeName( &AppearanceSectionDef::_listGroup ).c_str(), groups );
    }

    bool BodyCustomizationViewModel::setSectionDyeable( BodyDataEditModel& visuals, const BodyCustomizationViewState::SectionRow& row, bool bDyeable )
    {
        const string name = XMLFields::getFieldAttributeName( &AppearanceSectionDef::_bDyeable );
        return visuals.setAttribute( BodyCustomizationViewModelInternal::makeSectionPath( row ), name.c_str(), bDyeable ? "true" : "false" );
    }

    optional<uint32> BodyCustomizationViewModel::findSectionRow( const BodyCustomizationViewState& state, const hashed_string& section )
    {
        return VectorUtil::findIndexBy<&BodyCustomizationViewState::SectionRow::_section, uint32>( state._listSection, section );
    }

    bool BodyCustomizationViewModel::placeSkinLayer( AppearanceEditModel& model, uint32 index, const float2& uv )
    {
        const vector<SkinLayerValue>& listLayer = model.getSelection()._listSkinLayer;
        if ( index >= listLayer.size() )
            return false;
        SkinLayerValue value = listLayer[index];
        value._offset        = float2{ MathUtil::saturate( uv._x ), MathUtil::saturate( uv._y ) };
        return model.setSkinLayer( index, value );
    }

    void BodyCustomizationViewModel::applyPreview( GameObject* pBody, const PreviewCommand& command )
    {
        if ( command._action == PreviewAction::ActionTag )
        {
            // 줄은 프로필의 선언된 태그에서 왔다(`gather`) — 못 찾는 이름은 없다.
            const optional<TagID> declared = TagRegistry::find( command._name.view() );
            if ( pBody == nullptr || declared.has_value() == false )
                return;
            if ( command._bOn == SW_TRUE )
                pBody->addTag( *declared );
            else
                pBody->removeTag( *declared );
            return;
        }
        CharacterBodyDynamicsComponent* const pDynamics = BodyCustomizationViewModelInternal::findDynamics( pBody );
        if ( pDynamics == nullptr )
            return;
        switch ( command._action )
        {
            case PreviewAction::Hit:
            case PreviewAction::Step:
            {
                pDynamics->addImpulse( float3{ 0.0f, command._action == PreviewAction::Hit ? kPreviewHitSpeed : kPreviewStepSpeed, 0.0f } );
                return;
            }
            case PreviewAction::Fluid:
            {
                pDynamics->triggerFluid( command._name, kPreviewFluidSeconds.toSecondsFloat32(), 1.0f ); // 명령(Exec) 인자는 단위 접미가 없어 float 초다
                return;
            }
            case PreviewAction::ClearSmears:
            {
                pDynamics->clearSmears();
                return;
            }
            case PreviewAction::ActionTag:
            {
                return; // 위에서 처리했다
            }
        }
    }
} // namespace sw::editor

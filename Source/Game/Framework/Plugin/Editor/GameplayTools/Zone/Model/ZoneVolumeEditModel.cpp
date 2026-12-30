#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Zone/Model/ZoneVolumeEditModel.h"

#include "Core/Container/unordered_map.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Editor/Panels/Level/Inspector/Model/InspectorComponentEditModel.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridObjectEdit.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneVolumeComponent.h"

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kZoneVolumeEditModelField{};
        template <>
        constexpr PrivateField<&ZoneVolumeComponent::_zoneProfile> kZoneVolumeEditModelField<struct ProfileReference>{};

        struct ZoneVolumeEditModelInternal
        {
            /** @brief 모듈 이름 → 모듈입니다. */
            using BehaviorIndex = unordered_map<hashed_string, const ZoneBehaviorDef*>;

            /** @brief 이름 색인입니다. 겹친 이름은 첫 모듈입니다. */
            static BehaviorIndex indexByName( const vector<ZoneBehaviorDef>& listBehavior )
            {
                BehaviorIndex mapBehavior;
                for ( const ZoneBehaviorDef& behavior : listBehavior )
                {
                    mapBehavior.emplace( behavior._name, &behavior );
                }
                return mapBehavior;
            }

            /** @brief 색인에서 @p name 의 모듈입니다. 없으면 nullptr 입니다. */
            static const ZoneBehaviorDef* findIndexed( const BehaviorIndex& mapBehavior, const hashed_string& name )
            {
                const auto iter = mapBehavior.find( name );
                return iter != mapBehavior.end() ? iter->second : nullptr;
            }

            /** @brief 이 자리의 덮어쓰기 항목(없으면 nullptr)과 프리셋에 그 모듈이 있는지로 출처를 정합니다. */
            static ZoneBehaviorOrigin classifyOrigin( const ZoneBehaviorDef* pOverride, bool bInPreset )
            {
                if ( pOverride == nullptr )
                    return ZoneBehaviorOrigin::Inherited;
                if ( bInPreset == false )
                    return ZoneBehaviorOrigin::Added;
                switch ( pOverride->_op )
                {
                    case ZoneOverrideOp::Merge:
                        return ZoneBehaviorOrigin::Changed;
                    case ZoneOverrideOp::Replace:
                        return ZoneBehaviorOrigin::Replaced;
                    case ZoneOverrideOp::Remove:
                        return ZoneBehaviorOrigin::Removed;
                }
                return ZoneBehaviorOrigin::Changed;
            }

            static ZoneVolumeEditModel::BehaviorRow makeRow( const hashed_string& name, const ZoneBehaviorDef* pMerged, const ZoneBehaviorDef* pOverride, bool bInPreset )
            {
                ZoneVolumeEditModel::BehaviorRow row;
                row._name           = name;
                row._origin         = classifyOrigin( pOverride, bInPreset );
                row._bParamEditable = pOverride == nullptr || pOverride->_op == ZoneOverrideOp::Merge;
                if ( pMerged == nullptr )
                    return row;
                row._type      = pMerged->_type;
                row._condition = pMerged->_condition;
                for ( const ZoneParamDef& param : pMerged->_listParam )
                {
                    const bool bOwn = pOverride != nullptr && pOverride->findParam( param._name ) != nullptr;
                    row._listParam.push_back( ZoneVolumeEditModel::ParamRow{ param._name, param._value, bOwn, bOwn && bInPreset } );
                }
                return row;
            }

            /** @brief 덮어쓰기 목록을 고치는 @p edit(`void( vector<ZoneBehaviorDef>& )`)를 되돌리기 기록과 함께 게임 단계에 요청합니다. @p edit 는 값만 붙잡는다. */
            template <typename TEdit>
            static void requestOverrideEdit( const EditorPropertyGridTarget& target, const utf8* pUndoLabel, TEdit&& edit )
            {
                // 편집(글을 든다)을 값으로 캡처하면 인라인 버퍼(40 B)를 넘어 공유 사본으로 넘긴다.
                InspectorComponentEditModel::requestComponentEdit( target, SW_DELEGATE_LAMBDA( InspectorComponentEditModel::ComponentEditDelegate, [pUndoLabel, pEdit = make_shared<const std::decay_t<TEdit>>( std::forward<TEdit>( edit ) )]( Component& component, EditorTransaction& transaction )
                {
                    ZoneVolumeComponent& volume = static_cast<ZoneVolumeComponent&>( component ); // 이 형에 등록한 확장의 대상이다
                    PropertyGridObjectEdit::applyObjectEdit( transaction, &volume.getOwner(), pUndoLabel, [&volume, &pEdit]()
                    { ( *pEdit )( volume.getModuleOverrides() ); } );
                } ) );
            }
        };
    } // namespace

    const TypeInfo* ZoneVolumeEditModel::getZoneVolumeComponentType()
    {
        return ZoneVolumeComponent::StaticType();
    }

    bool ZoneVolumeEditModel::gather( const EditorPropertyGridTarget& target, ViewState& outState )
    {
        outState                           = ViewState{};
        const ZoneVolumeComponent* pVolume = static_cast<const ZoneVolumeComponent*>( InspectorComponentEditModel::findComponent( target ) ); // 이 형에 등록한 확장이다
        if ( pVolume == nullptr )
            return false;
        const shared_ptr<const ZoneProfile> pPreset = kZoneVolumeEditModelField<ProfileReference>.read( *pVolume ).load().snapshot();
        outState._bHasProfile                       = pPreset != nullptr;
        if ( pPreset == nullptr )
            return true;
        ZoneProfile merged;
        outState._bOverridesValid = pVolume->composeProfile( merged );
        populateRows( pPreset->_listModule, merged._listModule, pVolume->getModuleOverrides(), outState._listBehavior );
        return true;
    }

    void ZoneVolumeEditModel::populateRows( const vector<ZoneBehaviorDef>& listPreset, const vector<ZoneBehaviorDef>& listMerged, const vector<ZoneBehaviorDef>& listOverride, vector<BehaviorRow>& outListRow )
    {
        using Internal = ZoneVolumeEditModelInternal;
        outListRow.clear();
        const Internal::BehaviorIndex mapPreset   = Internal::indexByName( listPreset );
        const Internal::BehaviorIndex mapMerged   = Internal::indexByName( listMerged );
        const Internal::BehaviorIndex mapOverride = Internal::indexByName( listOverride );
        // 뺀 모듈도 줄로 남겨 되돌릴 수 있게 한다.
        for ( const ZoneBehaviorDef& preset : listPreset )
        {
            outListRow.push_back( Internal::makeRow( preset._name, Internal::findIndexed( mapMerged, preset._name ), Internal::findIndexed( mapOverride, preset._name ), true ) );
        }
        for ( const ZoneBehaviorDef& over : listOverride )
        {
            if ( Internal::findIndexed( mapPreset, over._name ) == nullptr )
                outListRow.push_back( Internal::makeRow( over._name, Internal::findIndexed( mapMerged, over._name ), &over, false ) );
        }
    }

    void ZoneVolumeEditModel::requestRevertBehavior( const EditorPropertyGridTarget& target, const hashed_string& behavior )
    {
        ZoneVolumeEditModelInternal::requestOverrideEdit( target, SW_LOCKEY( "EdUndo", "ZoneRevertModule" ), [behavior]( vector<ZoneBehaviorDef>& listOverride )
        { (void)ZoneBehaviorDef::revertOverrideModule( listOverride, behavior ); } );
    }

    void ZoneVolumeEditModel::requestRevertParam( const EditorPropertyGridTarget& target, const hashed_string& behavior, const hashed_string& param )
    {
        ZoneVolumeEditModelInternal::requestOverrideEdit( target, SW_LOCKEY( "EdUndo", "ZoneRevertParam" ), [behavior, param]( vector<ZoneBehaviorDef>& listOverride )
        { (void)ZoneBehaviorDef::revertOverrideParam( listOverride, behavior, param ); } );
    }

    void ZoneVolumeEditModel::requestOverrideParam( const EditorPropertyGridTarget& target, const hashed_string& behavior, const hashed_string& param, string_view value )
    {
        ZoneVolumeEditModelInternal::requestOverrideEdit( target, SW_LOCKEY( "EdUndo", "ZoneOverrideParam" ), [behavior, param, text = string( value )]( vector<ZoneBehaviorDef>& listOverride )
        { (void)ZoneBehaviorDef::setOverrideParam( listOverride, behavior, param, text ); } );
    }
} // namespace sw::editor

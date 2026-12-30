#include "pch.h"

#include "Dev/Engine/System/Config/Network/NetEmulationPresetTable.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

#include "Foundation/Network/Transport/Datagram/NetEmulationTransport.h"

namespace sw
{
    /** @brief 회선 흉내 프리셋 표의 데이터 파일 종류입니다(스키마 테스트가 이 줄로 표를 읽어 본다). */
    SW_ASSET_TYPE( NetEmulationPresets, AssetTypeDesc::makeDataFile( "netemulationpresets", AssetTypeDesc::PathRule{ "engine/", {}, ".presets.xml" }, AssetTypeLoader::of<NetEmulationPresetTable>() ) );

    NetEmulationConditions NetEmulationPresetDef::makeConditions() const
    {
        NetEmulationConditions conditions;
        conditions._latency                 = _latency;
        conditions._jitter                  = _jitter;
        conditions._lossRate                = _lossPercent / constant::ratio::kPercent<float32>;
        conditions._duplicateRate           = _duplicatePercent / constant::ratio::kPercent<float32>;
        conditions._reorderRate             = _reorderPercent / constant::ratio::kPercent<float32>;
        conditions._bandwidthBytesPerSecond = _bandwidthKilobytesPerSecond * static_cast<int32>( constant::memory::kBytesPerKilobyte );
        return conditions;
    }

    void NetEmulationPresetTable::validate( ValidationContext& context ) const
    {
        if ( _listPreset.empty() )
            context.addError( "Net.PresetTableEmpty", "no presets in <_listPreset>" );
        for ( size_t presetIndex = 0; presetIndex < _listPreset.size(); ++presetIndex )
        {
            const NetEmulationPresetDef& preset = _listPreset[presetIndex];
            if ( preset._name.empty() )
            {
                context.addError( "NetEmulationPresetTable.PresetNoName", "preset %# has no _name", static_cast<int32>( presetIndex ) );
                continue;
            }
            // 원소의 `Min` · `Max` 는 `loadDesc` 가 본다(`PropertyConstraints::collectRangeErrors` 는 시퀀스 원소까지 본다).
            for ( size_t otherIndex = 0; otherIndex < presetIndex; ++otherIndex )
            {
                if ( StringUtil::equals( _listPreset[otherIndex]._name, preset._name, TextCase::IgnoreCase ) )
                    context.addError( "Net.PresetDuplicate", "preset '%#' appears twice", preset._name.c_str() );
            }
        }
    }

    const NetEmulationPresetDef* NetEmulationPresetTable::findPreset( string_view name ) const
    {
        return VectorUtil::findIf( _listPreset, [&]( const NetEmulationPresetDef& preset )
        { return StringUtil::equals( preset._name, name, TextCase::IgnoreCase ); } );
    }

    bool NetEmulationPresetTable::tryGetConditions( string_view name, NetEmulationConditions& outConditions ) const
    {
        const NetEmulationPresetDef* pPreset = findPreset( name );
        if ( pPreset == nullptr )
            return false;
        outConditions = pPreset->makeConditions();
        return true;
    }

    string NetEmulationPresetTable::makePresetNames() const
    {
        string names;
        StringUtil::appendJoined( names, _listPreset, ", ", []( const NetEmulationPresetDef& preset ) -> const string&
        { return preset._name; } );
        return names;
    }
} // namespace sw

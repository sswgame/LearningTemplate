#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneProfile.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"
#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"

namespace sw
{
    namespace
    {
        /** @brief @p over 가 적은 칸만 @p inoutBase 에 얹습니다(종류 · 모듈 에셋 · 조건 · 대상, 매개변수는 이름으로, 경우는 이름으로). 경우의 바꾸기 · 빼기가 없는 이름이면 false 입니다. */
        bool mergeModule( ZoneBehaviorDef& inoutBase, const ZoneBehaviorDef& over, string_view sourceName )
        {
            if ( over._type.empty() == false )
                inoutBase._type = over._type;
            if ( over._modulePath.isSet() )
                inoutBase._modulePath = over._modulePath;
            if ( over._condition.empty() == false )
                inoutBase._condition = over._condition;
            if ( over._target != ZoneTargetRole::Inherit )
                inoutBase._target = over._target;
            for ( const ZoneParamDef& param : over._listParam )
            {
                ZoneParamDef* pExisting = VectorUtil::findBy<&ZoneParamDef::_name>( inoutBase._listParam, param._name );
                if ( pExisting != nullptr )
                    pExisting->_value = param._value;
                else
                    inoutBase._listParam.push_back( param );
            }
            bool bOk = true;
            for ( const ZoneCaseDef& caseDef : over._listCase )
            {
                const optional<size_t> found  = VectorUtil::findIndexBy<&ZoneCaseDef::_name>( inoutBase._listCase, caseDef._name );
                const bool             bFound = found.has_value();
                if ( caseDef._op != ZoneOverrideOp::Merge && bFound == false )
                {
                    SW_LOG_ERROR_ID( "Zone.OverrideCaseMissing", "%#: module '%#' has no case '%#' to replace or remove", sourceName, inoutBase._name.c_str(), caseDef._name.c_str() );
                    bOk = false;
                    continue;
                }
                if ( caseDef._op == ZoneOverrideOp::Remove )
                {
                    VectorUtil::removeAt( inoutBase._listCase, *found );
                    continue;
                }
                ZoneCaseDef merged = caseDef;
                merged._op         = ZoneOverrideOp::Merge;
                if ( bFound == false )
                {
                    inoutBase._listCase.push_back( merged );
                    continue;
                }
                if ( caseDef._op == ZoneOverrideOp::Merge )
                {
                    merged._condition = caseDef._condition.empty() ? inoutBase._listCase[*found]._condition : caseDef._condition;
                    merged._do        = caseDef._do.empty() ? inoutBase._listCase[*found]._do : caseDef._do;
                }
                inoutBase._listCase[*found] = merged;
            }
            return bOk;
        }
    } // namespace

    SW_MODULE_SHARED_ASSET_CACHE( ZoneProfiles, ZoneProfile, SW_GAME_API, ZoneProfile::kAssetType.withLoader( AssetTypeLoader::of<ZoneProfile>( MemoryTag::Game ) ) );
    SW_MODULE_SHARED_ASSET_CACHE( ZoneBehaviors, ZoneBehaviorDef, SW_GAME_API, ZoneBehaviorDef::kAssetType.withLoader( AssetTypeLoader::of<ZoneBehaviorDef>( MemoryTag::Game ) ) );

    void ZoneBehaviorDef::validate( ValidationContext& context ) const
    {
        // 모듈 에셋은 끝이다 — 다른 모듈 에셋을 가리키면 사슬이 프로필 상속과 겹친다(변형은 모듈 에셋의 `_base` 로 한다).
        if ( _modulePath.isSet() || _type.empty() )
            context.addError( "Zone.ModuleAssetInvalid", "a zone module asset needs _type and cannot name another _modulePath" );
    }

    const ZoneParamDef* ZoneBehaviorDef::findParam( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&ZoneParamDef::_name>( _listParam, name );
    }

    bool ZoneProfile::postLoad( string_view path )
    {
        bool bOk = true;
        for ( size_t moduleIndex = 0; bOk && moduleIndex < _listModule.size(); ++moduleIndex )
        {
            ZoneBehaviorDef& module = _listModule[moduleIndex];
            // 파일 층의 `_op` 는 합치기가 먼저 소비한다 — 남아 있으면 부모 없는 파일에 적은 것이다(뺄 것이 없다).
            if ( module._op != ZoneOverrideOp::Merge )
            {
                SW_LOG_ERROR_ID( "Zone.OpWithoutBase", "%#: module '%#' has _op but the profile has no _base to merge into", path, module._name.c_str() );
                bOk = false;
                break;
            }
            if ( module._modulePath.isSet() )
            {
                shared_ptr<const ZoneBehaviorDef> pAsset = SharedAssetCache<ZoneBehaviorDef>::load( module._modulePath.get() ).snapshot();
                if ( pAsset == nullptr )
                {
                    SW_LOG_ERROR_ID( "Zone.ModuleAssetMissing", "%#: module '%#' names '%#', which could not be read", path, module._name.c_str(), module._modulePath.c_str() );
                    bOk = false;
                    break;
                }
                // 에셋이 출발이고 프로필이 적은 칸이 그 위에 얹힌다 — 덮어쓰기 층과 같은 합치기다.
                ZoneBehaviorDef merged = *pAsset;
                merged._name           = module._name;
                merged._modulePath     = module._modulePath;
                bOk                    = mergeModule( merged, module, path );
                module                 = merged;
            }
            const optional<size_t> firstIndex = VectorUtil::findIndexBy<&ZoneBehaviorDef::_name>( _listModule, module._name );
            const bool             bRepeated  = firstIndex.has_value() && *firstIndex < moduleIndex;
            if ( bOk && bRepeated )
            {
                SW_LOG_ERROR_ID( "Zone.ModuleDuplicate", "%#: module '%#' appears twice", path, module._name.c_str() );
                bOk = false;
            }
            if ( bOk && module._type.empty() )
            {
                SW_LOG_ERROR_ID( "Zone.ModuleTypeMissing", "%#: module '%#' has no _type (and no module asset that gives one)", path, module._name.c_str() );
                bOk = false;
            }
        }
        return bOk;
    }

    bool ZoneBehaviorDef::isEmptyOverride() const
    {
        return _op == ZoneOverrideOp::Merge && _type.empty() && _modulePath.isSet() == false && _condition.empty() && _target == ZoneTargetRole::Inherit && _listParam.empty() &&
               _listCase.empty();
    }

    bool ZoneBehaviorDef::setOverrideParam( vector<ZoneBehaviorDef>& inoutListOverride, const hashed_string& moduleName, const hashed_string& paramName, string_view value )
    {
        ZoneBehaviorDef* pOver = VectorUtil::findBy<&ZoneBehaviorDef::_name>( inoutListOverride, moduleName );
        if ( pOver == nullptr )
        {
            ZoneBehaviorDef over;
            over._name = moduleName;
            over._op   = ZoneOverrideOp::Merge;
            inoutListOverride.push_back( std::move( over ) );
            pOver = &inoutListOverride.back();
        }
        if ( pOver->_op != ZoneOverrideOp::Merge )
            return false; // 통째로 바꾸기 · 빼기는 매개변수 하나를 얹는 항목이 아니다
        ZoneParamDef* const pParam = VectorUtil::findBy<&ZoneParamDef::_name>( pOver->_listParam, paramName );
        if ( pParam != nullptr )
        {
            pParam->_value = string( value );
            return true;
        }
        ZoneParamDef param;
        param._name  = paramName;
        param._value = string( value );
        pOver->_listParam.push_back( std::move( param ) );
        return true;
    }

    bool ZoneBehaviorDef::revertOverrideParam( vector<ZoneBehaviorDef>& inoutListOverride, const hashed_string& moduleName, const hashed_string& paramName )
    {
        const optional<size_t> overIndex = VectorUtil::findIndexBy<&ZoneBehaviorDef::_name>( inoutListOverride, moduleName );
        if ( overIndex.has_value() == false || VectorUtil::removeSingleBy<&ZoneParamDef::_name>( inoutListOverride[*overIndex]._listParam, paramName ) == 0 )
            return false;
        if ( inoutListOverride[*overIndex].isEmptyOverride() )
            VectorUtil::removeAt( inoutListOverride, *overIndex ); // 빈 합치기 항목은 남기지 않는다 — "바꿈" 으로 보이면 안 된다
        return true;
    }

    bool ZoneBehaviorDef::revertOverrideModule( vector<ZoneBehaviorDef>& inoutListOverride, const hashed_string& moduleName )
    {
        return VectorUtil::removeSingleBy<&ZoneBehaviorDef::_name>( inoutListOverride, moduleName ) > 0;
    }

    bool ZoneProfile::applyOverrides( const vector<ZoneBehaviorDef>& listOverride, string_view sourceName )
    {
        bool bOk = true;
        for ( const ZoneBehaviorDef& over : listOverride )
        {
            const optional<size_t> found  = VectorUtil::findIndexBy<&ZoneBehaviorDef::_name>( _listModule, over._name );
            const bool             bFound = found.has_value();
            if ( over._op != ZoneOverrideOp::Merge && bFound == false )
            {
                SW_LOG_ERROR_ID( "Zone.OverrideModuleMissing", "%#: the profile has no module '%#' to replace or remove", sourceName, over._name.c_str() );
                bOk = false;
                continue;
            }
            if ( over._op == ZoneOverrideOp::Remove )
            {
                VectorUtil::removeAt( _listModule, *found );
                continue;
            }
            ZoneBehaviorDef base = ( bFound && over._op == ZoneOverrideOp::Merge ) ? _listModule[*found] : ZoneBehaviorDef{};
            base._name           = over._name;
            // 바꾸는 모듈 · 더하는 모듈도 모듈 에셋을 가리킬 수 있다 — 에셋이 출발이고 적은 칸이 얹힌다.
            const DataPath& assetPath     = over._modulePath.isSet() ? over._modulePath : base._modulePath;
            const bool      bNewFromAsset = bFound == false && assetPath.isSet();
            if ( over._modulePath.isSet() || bNewFromAsset )
            {
                shared_ptr<const ZoneBehaviorDef> pAsset = SharedAssetCache<ZoneBehaviorDef>::load( assetPath.get() ).snapshot();
                if ( pAsset == nullptr )
                {
                    SW_LOG_ERROR_ID( "Zone.ModuleAssetMissing", "%#: module '%#' names '%#', which could not be read", sourceName, over._name.c_str(), assetPath.c_str() );
                    bOk = false;
                    continue;
                }
                base       = *pAsset;
                base._name = over._name;
            }
            bOk      = mergeModule( base, over, sourceName ) && bOk;
            base._op = ZoneOverrideOp::Merge;
            if ( bFound )
                _listModule[*found] = base;
            else
                _listModule.push_back( base );
        }
        for ( const ZoneBehaviorDef& module : _listModule )
        {
            if ( module._type.empty() )
            {
                SW_LOG_ERROR_ID( "Zone.ModuleTypeMissing", "%#: module '%#' has no _type after the overrides", sourceName, module._name.c_str() );
                bOk = false;
            }
        }
        return bOk;
    }

    void ZoneProfile::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        for ( const ZoneBehaviorDef& module : _listModule )
        {
            // 동작 칸의 이름은 모듈 종류가 정한다(`do` · …) — 모든 값을 보고, 호출이 아닌 값(수 · 식)은 건너뛰어진다.
            for ( const ZoneParamDef& param : module._listParam )
            {
                ComponentAssetPathUtil::appendActionListPaths( param._value, inoutListPath );
            }
            for ( const ZoneCaseDef& caseDef : module._listCase )
            {
                ComponentAssetPathUtil::appendActionListPaths( caseDef._do, inoutListPath );
            }
        }
    }
} // namespace sw

#include "pch.h"

#include "Foundation/Reflection/FunctionInfo.h"

#include "Core/Log/FatalFormat.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeRegistry.h"

/**
 * @file FunctionInfo.cpp
 * @brief 함수 · 인자 · 이벤트의 리플렉션 정보입니다.
 */
namespace sw
{
    FunctionInfo::FunctionInfo() noexcept
        : _name{}
        , _hashName{}
        , _returnTypeName{}
        , _listParameter{}
        , _metadata{}
        , _invoker{}
        , _pReturnType{ nullptr }
    {
    }

    FunctionInfo::FunctionInfo( const FunctionDesc& desc )
        : _name{ desc._pName }
        , _hashName{ desc._pLookupName }
        , _returnTypeName{ desc._pReturnTypeName }
        , _listParameter{}
        , _metadata{}
        , _invoker{ desc._pConstruct != nullptr ? SW_DELEGATE_METHOD( Delegate<TaskValue( void*, const TaskArgs& )>, &FunctionDesc::invokeConstructor, &desc ) // 표는 정적 저장소라 줄 주소가 모듈 수명 동안 산다
                                                : SW_DELEGATE_LAMBDA( Delegate<TaskValue( void*, const TaskArgs& )>, desc._pInvoke ) }
        , _pReturnType{ desc._pReturnType }
    {
        _listParameter.reserve( desc._parameterCount );
        for ( uint32 index = 0; index < desc._parameterCount; ++index )
        {
            _listParameter.emplace_back( desc._pParameters[index] );
        }
        if ( desc.hasMetadata() )
            desc.applyTo( _metadata.edit() );
    }

    TaskValue FunctionDesc::invokeConstructor( void* pObject, const TaskArgs& args ) const
    {
        _pConstruct( pObject, args );
        return TaskValue{};
    }

    void FunctionDesc::applyTo( FunctionMetadata& outMetadata ) const
    {
        outMetadata._flags             = _flags;
        outMetadata._netRole           = _netRole;
        outMetadata._maxCallsPerSecond = _maxCallsPerSecond;
    }

    void PropertyMetadataDesc::applyTo( PropertyMetadata& outMetadata ) const
    {
        outMetadata._flags          = _flags;
        outMetadata._minRange       = _minRange;
        outMetadata._maxRange       = _maxRange;
        outMetadata._unit           = _unit;
        outMetadata._maxCount       = _maxCount;
        outMetadata._pApplyDefault  = _pApplyDefault;
        outMetadata._pReadMinRange  = _pReadMinRange;
        outMetadata._pReadMaxRange  = _pReadMaxRange;
        outMetadata._pEditCondition = _pEditCondition;
        for ( uint32 index = 0; index < _textCount; ++index )
        {
            const utf8* const pText = _pText[index]._pText;
            switch ( _pText[index]._kind )
            {
                case PropertyMetadataTextKind::DefaultValue:
                    outMetadata._defaultValue = pText;
                    break;
                case PropertyMetadataTextKind::AssetType:
                    outMetadata._assetType = pText;
                    break;
                case PropertyMetadataTextKind::CatalogKeyTag:
                    outMetadata._catalogKeyTag = pText;
                    break;
                case PropertyMetadataTextKind::RepNotify:
                    outMetadata._repNotify = hashed_string{ pText };
                    break;
                case PropertyMetadataTextKind::NameSource:
                    outMetadata._nameSource = hashed_string{ pText };
                    break;
                case PropertyMetadataTextKind::ItemElement:
                    outMetadata._itemElement = pText;
                    break;
            }
        }
    }

    const string* FunctionInfo::findCustomMeta( const hashed_string& key ) const noexcept
    {
        return _metadata->getEditor().findCustomMeta( key );
    }

    FunctionParameterInfo::FunctionParameterInfo() noexcept
        : _name{}
        , _typeName{}
        , _defaultValue{}
        , _defaultArgument{}
        , _pType{ nullptr }
        , _handleTargetTypeName{}
    {
    }

    FunctionParameterInfo::FunctionParameterInfo( string name, string typeName, const ReflectTypeOps* pType, hashed_string handleTargetTypeName )
        : _name{ std::move( name ) }
        , _typeName{ std::move( typeName ) }
        , _defaultValue{}
        , _defaultArgument{}
        , _pType{ pType }
        , _handleTargetTypeName{ std::move( handleTargetTypeName ) }
    {
    }

    FunctionParameterInfo::FunctionParameterInfo( const FunctionParameterDesc& desc )
        : _name{ desc._pName }
        , _typeName{ desc._pTypeName }
        , _defaultValue{ desc._pDefaultValue }
        , _defaultArgument{ desc._pDefaultArgument != nullptr ? desc._pDefaultArgument : "" }
        , _pType{ desc._pType }
        , _handleTargetTypeName{ desc._pHandleTargetTypeName != nullptr ? hashed_string( desc._pHandleTargetTypeName ) : hashed_string{} }
    {
        // 기본 인자가 있는지는 보이는 글(`hasDefaultValue`)이 정하고 값은 평가한 글이 준다 — 하나만 있으면 빠진 값이 조용히 "기본 생성" 이 된다.
        const bool bDisplayed = _defaultValue.empty() == false;
        if ( bDisplayed != ( desc._pDefaultArgument != nullptr ) )
            reportFatalError( "함수 인자 '%#' 의 기본 인자 글과 평가한 값 가운데 하나만 있다 - 생성 코드(FunctionParameterDesc)는 둘을 함께 쓴다", _name );
    }

    EventInfo::EventInfo( const EventDesc& desc )
        : _name{ desc._pName }
        , _listParameter{}
        , _metadata{}
        , _pOps{ nullptr }
        , _offset{ desc._offset }
    {
        _listParameter.reserve( desc._parameterCount );
        for ( uint32 index = 0; index < desc._parameterCount; ++index )
        {
            _listParameter.emplace_back( desc._pParameters[index] );
        }
        setOps( desc._pOps ); // 인자 변환 표는 필드 타입의 템플릿 인자에서 온다
    }

    EventInfo::EventInfo() noexcept
        : _name{}
        , _listParameter{}
        , _metadata{}
        , _pOps{ nullptr }
        , _offset{ 0 }
    {
    }

    void EventInfo::setOps( const ReflectEventOps* pOps )
    {
        _pOps = pOps;
        if ( pOps == nullptr )
            return;
        // 선언에서 이름을 못 읽은 인자도 자리는 있어야 한다 — 부르기 · 묶기는 템플릿 인자 수를 따른다.
        if ( _listParameter.size() < pOps->_parameterCount )
            _listParameter.resize( pOps->_parameterCount );
        for ( uint32 paramIndex = 0; paramIndex < pOps->_parameterCount; ++paramIndex )
        {
            FunctionParameterInfo& parameter = _listParameter[paramIndex];
            parameter._pType                 = pOps->_ppParameterType[paramIndex];
            if ( parameter._typeName.empty() && parameter._pType != nullptr )
                parameter._typeName = string( parameter._pType->_pGetTypeName().c_str() );
        }
    }
} // namespace sw

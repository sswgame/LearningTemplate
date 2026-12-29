#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        /** @brief (종류, space, register) 가 같은 바인딩을 스테이지를 넘어 한 슬롯으로 모읍니다. */
        class ShaderBindingSlotCollector
        {
        public:
            explicit ShaderBindingSlotCollector( vector<ShaderBindingSlot>& listSlot )
                : _listSlot{ listSlot } {}

            ShaderBindingSlot& touch( ShaderBindingType type, const hashed_string& name, uint32 space, uint32 reg, uint32 arrayCount )
            {
                const uint64 key = ( static_cast<uint64>( type ) << 48 ) ^ ( static_cast<uint64>( space ) << 24 ) ^ static_cast<uint64>( reg );
                const auto   it  = _mapKeyToIndex.find( key );
                if ( it != _mapKeyToIndex.end() )
                {
                    ShaderBindingSlot& slot = _listSlot[it->second];
                    if ( slot._name.getHash() == 0 )
                        slot._name = name;
                    return slot;
                }

                ShaderBindingSlot slot{};
                slot._name          = name;
                slot._type          = type;
                slot._space         = space;
                slot._registerIndex = reg;
                slot._arrayCount    = arrayCount;

                const uint32 index = static_cast<uint32>( _listSlot.size() );
                _listSlot.push_back( std::move( slot ) );
                _mapKeyToIndex[key] = index;
                return _listSlot[index];
            }

            /** @brief 1) 상수 버퍼: 멤버 오프셋까지 채운다. */
            void collectConstantBuffers( const ShaderReflectionData& reflection )
            {
                for ( const ShaderBufferInfo& cb : reflection._listConstantBuffer )
                {
                    ShaderBindingSlot& slot = touch( ShaderBindingType::ConstantBuffer, hashed_string( static_cast<string_view>( cb._name ) ), cb._registerSpace, cb._bindPoint, 1 );
                    if ( slot._listCbMember.empty() )
                    {
                        slot._listCbMember = cb._listVariable;
                        slot._cbTotalSize  = cb._totalSize;
                    }
                    else
                    {
                        if ( slot._cbTotalSize == 0 )
                            slot._cbTotalSize = cb._totalSize;
                        // 같은 CB 를 다른 스테이지도 본다 — 한 스테이지라도 읽은 멤버는 읽은 것이다(VS 가 안 읽어도 PS 가 읽는다).
                        for ( const ShaderVariableInfo& stageMember : cb._listVariable )
                        {
                            if ( stageMember._usage != ShaderVariableUsage::Used )
                                continue;
                            for ( ShaderVariableInfo& member : slot._listCbMember )
                            {
                                if ( member._name == stageMember._name )
                                    member._usage = ShaderVariableUsage::Used;
                            }
                        }
                    }
                }
            }

            /** @brief 2) 텍스처, 샘플러, 버퍼 바인딩. */
            void collectResourceBindings( const ShaderReflectionData& reflection )
            {
                for ( const ShaderReflectionData::ReflectedBinding& res : reflection._listResource )
                {
                    const ShaderBindingType type = res._type;
                    if ( type == ShaderBindingType::Unknown )
                        continue;
                    // CB 는 위에서 이미 멤버 정보까지 등록했으므로 같은 슬롯에 합쳐진다.
                    const uint32 arrayCount = type == ShaderBindingType::ConstantBuffer ? 1u : res._bindCount;
                    touch( type, hashed_string( static_cast<string_view>( res._name ) ), res._registerSpace, res._bindPoint, arrayCount );
                }
            }

        private:
            vector<ShaderBindingSlot>&    _listSlot;
            unordered_map<uint64, uint32> _mapKeyToIndex;
        };

        /** @brief 3) 구조 버퍼 원소 stride: 리플렉션의 원소 레이아웃(_listStructuredElement)을 같은 이름의 슬롯에 붙인다.
         *  이 슬롯에 설정하는 버퍼(GPUScene 머티리얼 데이터, 폴백 원소)는 이 stride 로 만들어야 한다. */
        void attachStructuredElementStrides( const ShaderReflectionData& reflection, vector<ShaderBindingSlot>& listSlot )
        {
            for ( const ShaderBufferInfo& element : reflection._listStructuredElement )
            {
                if ( element._totalSize == 0 )
                    continue;
                const hashed_string name{ static_cast<string_view>( element._name ) };
                for ( ShaderBindingSlot& slot : listSlot )
                {
                    const bool bStructured         = ( slot._type == ShaderBindingType::StructuredBuffer || slot._type == ShaderBindingType::RwStructuredBuffer );
                    const bool bNeedsElementStride = bStructured && slot._name == name && slot._elementStride == 0;
                    if ( bNeedsElementStride )
                    {
                        slot._elementStride     = element._totalSize;
                        slot._listElementMember = element._listVariable;
                    }
                }
            }
        }

        struct ShaderBindingLayoutInternal
        {
            /** @brief 엔진 상수 버퍼 슬롯 @p slot 의 멤버를 @p outPlan 에 옮깁니다(값 키 · 자동 번호 키 · 오프셋, 배치 해시). */
            static void planEngineConstantBuffer( const ShaderBindingSlot& slot, ShaderEngineCbPlan& outPlan )
            {
                uint32 slotEnd = slot._cbTotalSize;
                uint64 hash    = 0;
                for ( const ShaderVariableInfo& member : slot._listCbMember )
                {
                    slotEnd = MathUtil::max( slotEnd, member._offset + member._size );

                    ShaderEngineCbPlan::Member planned{};
                    planned._valueKey = hashed_string( static_cast<string_view>( member._name ) );
                    planned._offset   = member._offset;
                    planned._size     = member._size;

                    shaderslot::BindlessIndexField indexField{};
                    uint64                         autoIndexKey = 0; // 번호 칸이 아니면 0, 맞으면 (출처, 서수) — 해시가 칸의 뜻을 가른다
                    if ( shaderslot::BindlessIndexField::tryParse( static_cast<string_view>( member._name ), indexField ) )
                    {
                        const bool bBuffer = indexField._source == shaderslot::BindlessIndexField::Source::EngineStructuredBuffer;
                        if ( bBuffer )
                            planned._autoIndexBuffer = static_cast<EngineStructuredBuffer>( indexField._ordinal );
                        else
                            planned._autoIndexTexture = static_cast<EngineTextureRole>( indexField._ordinal );
                        outPlan._bReadsMaterialIndex = outPlan._bReadsMaterialIndex || planned._autoIndexBuffer == EngineStructuredBuffer::Materials;
                        outPlan._bHasIndexField      = true;
                        autoIndexKey                 = ( static_cast<uint64>( bBuffer ? 2 : 1 ) << 32 ) | indexField._ordinal;
                    }

                    hash = Hash::compute<HashAlgorithm::Local>( hash, static_cast<uint64>( planned._valueKey.getHash() ) );
                    hash = Hash::compute<HashAlgorithm::Local>( hash, autoIndexKey );
                    hash = Hash::compute<HashAlgorithm::Local>( hash, ( static_cast<uint64>( planned._offset ) << 32 ) | planned._size );
                    outPlan._listMember.push_back( planned );
                }
                outPlan._size       = slotEnd;
                outPlan._layoutHash = Hash::compute<HashAlgorithm::Local>( hash, slotEnd );
            }

            /** @brief 두 블록의 멤버가 차례 · 이름 · 자리 · 형식까지 같은지입니다. 읽는지(`_usage`)는 바이트 배치와 무관해 견주지 않는다. */
            static bool hasSameMembers( const vector<ShaderVariableInfo>& listLeft, const vector<ShaderVariableInfo>& listRight )
            {
                if ( listLeft.size() != listRight.size() )
                    return false;
                for ( size_t index = 0; index < listLeft.size(); ++index )
                {
                    const ShaderVariableInfo& left       = listLeft[index];
                    const ShaderVariableInfo& right      = listRight[index];
                    const bool                bSamePlace = left._name == right._name && left._offset == right._offset && left._size == right._size;
                    const bool                bSameType  = left._scalar == right._scalar && left._rows == right._rows && left._columns == right._columns;
                    if ( bSamePlace == false || bSameType == false )
                        return false;
                }
                return true;
            }

            /** @brief @p pPacked 의 선언대로 싼 바이트를 @p pReader 의 선언으로 읽어도 되는지입니다. 읽지 않으면(@p pReader 가 nullptr) 참이다. */
            static bool canReadSlot( const ShaderBindingSlot* pReader, const ShaderBindingSlot* pPacked )
            {
                if ( pReader == nullptr )
                    return true;
                if ( pPacked == nullptr )
                    return false;
                const bool bSameSize = pReader->_elementStride == pPacked->_elementStride && pReader->_cbTotalSize == pPacked->_cbTotalSize;
                return bSameSize && hasSameMembers( pReader->_listElementMember, pPacked->_listElementMember ) && hasSameMembers( pReader->_listCbMember, pPacked->_listCbMember );
            }
        };
    } // namespace

    ShaderBindingLayout ShaderBindingLayout::make( const vector<pair<ShaderStage, const ShaderReflectionData*>>& listStageReflection )
    {
        ShaderBindingLayout        layout;
        ShaderBindingSlotCollector collector( layout._listSlot );
        for ( const auto& [stage, pReflection] : listStageReflection )
        {
            if ( pReflection == nullptr )
                continue;
            collector.collectConstantBuffers( *pReflection );
            collector.collectResourceBindings( *pReflection );
        }
        // 원소 stride 는 모든 스테이지의 슬롯이 모인 뒤에 붙인다.
        for ( const auto& [stage, pReflection] : listStageReflection )
        {
            if ( pReflection != nullptr )
                attachStructuredElementStrides( *pReflection, layout._listSlot );
        }

        layout.rebuildIndex();
        layout.computeBindPlan();
        return layout;
    }

    void ShaderBindingLayout::computeBindPlan()
    {
        _bUsesMaterialCb   = SW_FALSE;
        _bUsesMaterialData = SW_FALSE;
        for ( ShaderEngineCbPlan& plan : _arrEngineCbPlan )
        {
            plan = ShaderEngineCbPlan{};
        }
        _listResourceBindOp.clear();

        const hashed_string materialCbName{ shaderslot::cbname::kMaterial };

        for ( const ShaderBindingSlot& slot : _listSlot )
        {
            if ( slot._type == ShaderBindingType::ConstantBuffer )
            {
                if ( slot._name == materialCbName )
                {
                    _bUsesMaterialCb   = SW_TRUE;
                    _bUsesMaterialData = SW_TRUE;
                    continue;
                }
                EngineConstantBuffer engineBuffer{};
                if ( shaderslot::ShaderFieldNameUtil::tryGetEngineConstantBuffer( slot._name.view(), engineBuffer ) )
                    ShaderBindingLayoutInternal::planEngineConstantBuffer( slot, _arrEngineCbPlan[engineBuffer] );
                continue;
            }

            // 텍스처는 무엇이든 머티리얼로 본다. 번호가 머티리얼 데이터에서 오는지 리플렉션으로 가를 수 없고, 에뮬 백엔드는 칸 순번으로 읽는다(틀려도 덜 묶일 뿐이다).
            if ( slot._type == ShaderBindingType::Texture )
            {
                _bUsesMaterialData = SW_TRUE;
                continue;
            }
            EngineStructuredBuffer engineBuffer{};
            if ( slot._type != ShaderBindingType::StructuredBuffer || shaderslot::ShaderFieldNameUtil::tryGetEngineStructuredBuffer( slot._name.view(), engineBuffer ) == false )
                continue;
            if ( engineBuffer == EngineStructuredBuffer::Materials )
                _bUsesMaterialData = SW_TRUE;
            ResourceBindOp planned{};
            planned._lookupKey     = slot._name;
            planned._buffer        = engineBuffer;
            planned._registerIndex = slot._registerIndex;
            planned._elementStride = slot._elementStride;
            _listResourceBindOp.push_back( planned );
        }
    }

    void ShaderBindingLayout::rebuildIndex()
    {
        _mapNameToSlot.clear();
        for ( uint32& slotPlusOne : _arrEngineBufferSlotPlusOne )
        {
            slotPlusOne = 0;
        }
        for ( uint32 index = 0; index < _listSlot.size(); ++index )
        {
            const ShaderBindingSlot& slot = _listSlot[index];
            if ( slot._name.getHash() == 0 )
                continue;
            if ( _mapNameToSlot.try_emplace( slot._name, index ).second == false )
            {
                SW_LOG_TRACE_ID( "ShaderBindingLayout.DuplicateBindingNameSpace", "Duplicate binding name '%#' (space %#, register %#) — keeping first.",
                                 slot._name.c_str(), slot._space, slot._registerIndex );
                continue;
            }

            EngineStructuredBuffer engineBuffer{};
            if ( shaderslot::ShaderFieldNameUtil::tryGetEngineStructuredBuffer( slot._name.view(), engineBuffer ) )
                _arrEngineBufferSlotPlusOne[engineBuffer] = index + 1u;
        }
    }

    const ShaderBindingSlot* ShaderBindingLayout::find( const hashed_string& name ) const
    {
        auto it = _mapNameToSlot.find( name );
        return it != _mapNameToSlot.end() ? &_listSlot[it->second] : nullptr;
    }

    const ShaderBindingSlot* ShaderBindingLayout::find( EngineStructuredBuffer buffer ) const
    {
        // 머티리얼 없는 배치는 이 슬롯으로 폴백 버퍼의 stride 를 고른다. 못 찾으면 t5 를 비운 채 그려 Vulkan 이 장치를 잃는다(GPU-AV "Descriptor index 0 is uninitialized").
        const uint32 slotPlusOne = _arrEngineBufferSlotPlusOne[buffer];
        return slotPlusOne != 0 ? &_listSlot[slotPlusOne - 1u] : nullptr;
    }

    bool ShaderBindingLayout::canReadMaterialDataPackedFor( const ShaderBindingLayout& packed ) const
    {
        const hashed_string materialCbName{ shaderslot::cbname::kMaterial };
        return ShaderBindingLayoutInternal::canReadSlot( find( EngineStructuredBuffer::Materials ), packed.find( EngineStructuredBuffer::Materials ) ) &&
               ShaderBindingLayoutInternal::canReadSlot( find( materialCbName ), packed.find( materialCbName ) );
    }
} // namespace sw

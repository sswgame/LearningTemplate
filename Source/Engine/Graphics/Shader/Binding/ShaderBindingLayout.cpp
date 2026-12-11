#include "pch.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingLayout.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    namespace
    {
        /** @brief (종류, space, register) 가 같은 바인딩을 한 슬롯으로 모읍니다. 스테이지마다 가시성만 더합니다. */
        class ShaderBindingSlotCollector
        {
        public:
            explicit ShaderBindingSlotCollector( vector<ShaderBindingSlot>& listSlot )
                : _listSlot{ listSlot } {}

            ShaderBindingSlot& touch( ShaderBindingKind kind, const hashed_string& name, uint32 space, uint32 reg, uint32 arrayCount, ShaderStageFlag visibility )
            {
                const uint64 key = ( static_cast<uint64>( kind ) << 48 ) ^ ( static_cast<uint64>( space ) << 24 ) ^ static_cast<uint64>( reg );
                const auto   it  = _mapKeyToIndex.find( key );
                if ( it != _mapKeyToIndex.end() )
                {
                    ShaderBindingSlot& slot = _listSlot[it->second];
                    slot._visibility        = static_cast<ShaderStageFlag>( static_cast<uint8>( slot._visibility ) | static_cast<uint8>( visibility ) );
                    if ( slot._name.getHash() == 0 )
                        slot._name = name;
                    return slot;
                }

                ShaderBindingSlot slot{};
                slot._name          = name;
                slot._kind          = kind;
                slot._space         = space;
                slot._registerIndex = reg;
                slot._arrayCount    = arrayCount;
                slot._visibility    = visibility;

                const uint32 index = static_cast<uint32>( _listSlot.size() );
                _listSlot.push_back( std::move( slot ) );
                _mapKeyToIndex[key] = index;
                return _listSlot[index];
            }

            /** @brief 1) 상수 버퍼: 멤버 오프셋까지 채운다. */
            void collectConstantBuffers( const ShaderReflectionData& reflection, ShaderStageFlag visibility )
            {
                for ( const ShaderBufferInfo& cb : reflection._listConstantBuffer )
                {
                    ShaderBindingSlot& slot = touch( ShaderBindingKind::ConstantBuffer, hashed_string( static_cast<string_view>( cb._name ) ),
                                                     cb._registerSpace, cb._bindPoint, 1, visibility );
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
            void collectAssets( const ShaderReflectionData& reflection, ShaderStageFlag visibility )
            {
                for ( const ShaderReflectedBinding& res : reflection._listResource )
                {
                    const ShaderBindingKind kind = res._kind;
                    if ( kind == ShaderBindingKind::Unknown )
                        continue;
                    // CB 는 위에서 이미 멤버 정보까지 등록했으므로 가시성만 갱신한다.
                    const uint32 arrayCount = kind == ShaderBindingKind::ConstantBuffer ? 1u : res._bindCount;
                    touch( kind, hashed_string( static_cast<string_view>( res._name ) ), res._registerSpace, res._bindPoint, arrayCount, visibility );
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
                    const bool bStructured         = ( slot._kind == ShaderBindingKind::StructuredBuffer || slot._kind == ShaderBindingKind::RwStructuredBuffer );
                    const bool bNeedsElementStride = bStructured && slot._name == name && slot._elementStride == 0;
                    if ( bNeedsElementStride )
                    {
                        slot._elementStride     = element._totalSize;
                        slot._listElementMember = element._listVariable;
                    }
                }
            }
        }

        static_assert( kEngineConstantBufferCount == kEnumCount<EngineConstantBuffer>, "ShaderBindingLayout.h 의 엔진 상수 버퍼 수가 EngineConstantBuffer 와 다르다" );
        static_assert( kEngineStructuredBufferCount == kEnumCount<EngineStructuredBuffer>, "ShaderBindingLayout.h 의 엔진 구조 버퍼 수가 EngineStructuredBuffer 와 다르다" );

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

                    ShaderEngineCbMember planned{};
                    planned._valueKey = hashed_string( static_cast<string_view>( member._name ) );
                    planned._offset   = member._offset;
                    planned._size     = member._size;

                    shaderslot::BindlessIndexField indexField{};
                    if ( shaderslot::tryParseBindlessIndexField( static_cast<string_view>( member._name ), indexField ) )
                    {
                        planned._autoIndexKey = hashed_string( indexField._key );
                        if ( indexField._source == shaderslot::BindlessIndexField::Source::EngineStructuredBuffer )
                            planned._autoIndexBuffer = static_cast<EngineStructuredBuffer>( indexField._ordinal );
                    }

                    hash = Hash::compute<HashAlgorithm::Local>( hash, static_cast<uint64>( planned._valueKey.getHash() ) );
                    hash = Hash::compute<HashAlgorithm::Local>( hash, static_cast<uint64>( planned._autoIndexKey.getHash() ) );
                    hash = Hash::compute<HashAlgorithm::Local>( hash, ( static_cast<uint64>( planned._offset ) << 32 ) | planned._size );
                    outPlan._listMember.push_back( planned );
                }
                outPlan._size       = slotEnd;
                outPlan._layoutHash = Hash::compute<HashAlgorithm::Local>( hash, slotEnd );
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
            const ShaderStageFlag visibility = ShaderStageInfo::toFlag( stage );
            collector.collectConstantBuffers( *pReflection, visibility );
            collector.collectAssets( *pReflection, visibility );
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
            if ( slot._kind == ShaderBindingKind::ConstantBuffer )
            {
                if ( slot._name == materialCbName )
                {
                    _bUsesMaterialCb   = SW_TRUE;
                    _bUsesMaterialData = SW_TRUE;
                    continue;
                }
                EngineConstantBuffer engineBuffer{};
                if ( shaderslot::findEngineConstantBuffer( slot._name.view(), engineBuffer ) )
                    ShaderBindingLayoutInternal::planEngineConstantBuffer( slot, _arrEngineCbPlan[static_cast<uint32>( engineBuffer )] );
                continue;
            }

            // 텍스처는 무엇이든 머티리얼로 본다. 번호가 머티리얼 데이터에서 오는지 리플렉션으로 가를 수 없고, 에뮬 백엔드는 칸 순번으로 읽는다(틀려도 덜 묶일 뿐이다).
            if ( slot._kind == ShaderBindingKind::Texture )
            {
                _bUsesMaterialData = SW_TRUE;
                continue;
            }
            EngineStructuredBuffer engineBuffer{};
            if ( slot._kind != ShaderBindingKind::StructuredBuffer || shaderslot::tryFindEngineStructuredBuffer( slot._name.view(), engineBuffer ) == false )
                continue;
            if ( engineBuffer == EngineStructuredBuffer::Materials )
                _bUsesMaterialData = SW_TRUE;
            ShaderResourceBindOp planned{};
            planned._lookupKey     = hashed_string( shaderslot::getEngineStructuredBufferKey( engineBuffer ) );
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
            auto it = _mapNameToSlot.find( slot._name );
            if ( it != _mapNameToSlot.end() )
            {
                SW_LOG_TRACE_ID( "ShaderBindingLayout.DuplicateBindingNameSpace", "Duplicate binding name '%#' (space %#, register %#) — keeping first.",
                                 slot._name.c_str(), slot._space, slot._registerIndex );
                continue;
            }
            _mapNameToSlot[slot._name] = index;

            EngineStructuredBuffer engineBuffer{};
            if ( shaderslot::tryFindEngineStructuredBuffer( slot._name.view(), engineBuffer ) )
                _arrEngineBufferSlotPlusOne[static_cast<uint32>( engineBuffer )] = index + 1u;
        }
    }

    const ShaderBindingSlot* ShaderBindingLayout::find( hashed_string name ) const
    {
        auto it = _mapNameToSlot.find( name );
        return it != _mapNameToSlot.end() ? &_listSlot[it->second] : nullptr;
    }

    const ShaderBindingSlot* ShaderBindingLayout::find( EngineStructuredBuffer buffer ) const
    {
        // 머티리얼 없는 배치는 이 슬롯으로 폴백 버퍼의 stride 를 고른다. 못 찾으면 t5 를 비운 채 그려 Vulkan 이 장치를 잃는다(GPU-AV "Descriptor index 0 is uninitialized").
        const uint32 slotPlusOne = _arrEngineBufferSlotPlusOne[static_cast<uint32>( buffer )];
        return slotPlusOne != 0 ? &_listSlot[slotPlusOne - 1u] : nullptr;
    }
} // namespace sw

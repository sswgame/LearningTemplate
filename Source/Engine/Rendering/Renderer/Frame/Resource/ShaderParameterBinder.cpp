#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/ShaderParameterBinder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/span.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/IShaderResourceSink.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantRing.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantValues.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FrameResourceRegistry.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // EngineConstantValues
    // ------------------------------------------------------------------------------
    void EngineConstantValues::setBytes( const hashed_string& name, const void* pData, uint32 byteSize )
    {
        const bool bInvalidValueBytes = pData == nullptr || byteSize == 0 || byteSize > kMaxValueBytes;
        if ( bInvalidValueBytes )
            return;

        // 값이 실제로 달라질 때만 버전을 올린다. 같은 값을 다시 넣는 호출이 흔한데(패스마다 같은 플래그 · 텍셀을 다시 넣는다),
        // 그때마다 버전을 올리면 상수버퍼를 드로우마다 새로 만들게 된다.
        const uint32 found = findIndex( name );
        if ( found != constant::InvalidIndex::kUint32 )
        {
            Entry& entry = _listEntry[found];
            if ( entry._size == byteSize && Memory::compare( entry._data.data(), pData, byteSize ) == 0 )
                return;
            entry._size = byteSize;
            Memory::copy( entry._data.data(), pData, byteSize );
            ++_version;
            ++_arrBufferVersion[entry._buffer];
            return;
        }

        ++_version;
        Entry entry{};
        entry._name   = name;
        entry._size   = byteSize;
        entry._buffer = findBuffer( name );
        Memory::copy( entry._data.data(), pData, byteSize );
        ++_arrBufferVersion[entry._buffer];
        _listEntry.push_back( entry );
        insertIndex( static_cast<uint32>( _listEntry.size() - 1 ) );
    }

    EngineConstantBuffer EngineConstantValues::findBuffer( const hashed_string& name )
    {
        const optional<EngineConstant> constant = EngineConstantNames::getBuiltin().find( name );
        return constant.has_value() ? EngineConstantInfo::getBuffer( *constant ) : EngineConstantBuffer::Pass;
    }

    void EngineConstantValues::setMatrix( const hashed_string& name, const float4x4& value )
    {
        setBytes( name, &value, sizeof( float4x4 ) );
    }

    void EngineConstantValues::setFloat4( const hashed_string& name, const float4& value )
    {
        setBytes( name, &value, sizeof( float4 ) );
    }

    void EngineConstantValues::setFloat( const hashed_string& name, float32 value )
    {
        setBytes( name, &value, sizeof( float32 ) );
    }

    void EngineConstantValues::setUint( const hashed_string& name, uint32 value )
    {
        setBytes( name, &value, sizeof( uint32 ) );
    }

    const uint8* EngineConstantValues::find( const hashed_string& name, uint32& outSize ) const
    {
        const uint32 found = findIndex( name );
        if ( found == constant::InvalidIndex::kUint32 )
        {
            outSize = 0;
            return nullptr;
        }
        outSize = _listEntry[found]._size;
        return _listEntry[found]._data.data();
    }

    void EngineConstantValues::remove( const hashed_string& name )
    {
        const uint32 found = findIndex( name );
        if ( found == constant::InvalidIndex::kUint32 )
            return;
        ++_arrBufferVersion[_listEntry[found]._buffer];
        VectorUtil::removeAt( _listEntry, static_cast<size_t>( found ) );
        rebuildIndex( _listIndex.size() ); // 뒤 항목의 번호가 모두 당겨졌다(드문 길 — 확장 요소가 빌린 칸을 되돌릴 때)
        ++_version;
    }

    uint32 EngineConstantValues::findIndex( const hashed_string& name ) const
    {
        if ( _listIndex.empty() )
            return constant::InvalidIndex::kUint32;
        const size_t mask = _listIndex.size() - 1;
        for ( size_t slot = name.getIndex() & mask; _listIndex[slot] != 0; slot = ( slot + 1 ) & mask )
        {
            const uint32 entryIndex = _listIndex[slot] - 1u;
            if ( _listEntry[entryIndex]._name == name )
                return entryIndex;
        }
        return constant::InvalidIndex::kUint32;
    }

    void EngineConstantValues::insertIndex( uint32 entryIndex )
    {
        constexpr size_t kMinCapacity = 256; // 엔진 상수(약 100)가 절반 아래로 든다
        if ( _listEntry.size() * 2 > _listIndex.size() )
        {
            rebuildIndex( MathUtil::max( kMinCapacity, _listIndex.size() * 2 ) ); // 새 항목도 함께 들어간다
            return;
        }
        const size_t mask = _listIndex.size() - 1;
        size_t       slot = _listEntry[entryIndex]._name.getIndex() & mask;
        while ( _listIndex[slot] != 0 )
        {
            slot = ( slot + 1 ) & mask;
        }
        _listIndex[slot] = entryIndex + 1u;
    }

    void EngineConstantValues::rebuildIndex( size_t capacity )
    {
        _listIndex.assign( capacity, 0u );
        for ( uint32 entryIndex = 0; entryIndex < _listEntry.size(); ++entryIndex )
        {
            insertIndex( entryIndex );
        }
    }

    // ------------------------------------------------------------------------------
    // ShaderParameterBinder
    // ------------------------------------------------------------------------------
    namespace
    {
        /**
         * @brief `bindGraphics` 의 단계들입니다. 드로우마다 불리므로 이름 intern · 힙 할당을 하지 않습니다(레이아웃이 미리 계산해 둔 키만 읽는다).
         * @details 넘기는 bindless 번호는 `reportIndex` 로 알린다(`IShaderResourceSink`, 배포 구성은 접힌다).
         */
        struct ShaderParameterBinderInternal
        {
            static constexpr uint32 kEngineConstantAlignment = 16u;

            /** @brief 셰이더에 넘기는 텍스처 번호를 알립니다. @p pDevice 가 nullptr 이면 알리지 않는다(공유 버퍼를 채우는 길). */
            static void reportIndex( const IRHIDevice* pDevice, const hashed_string& passName, RHITextureSRVIndex index, const hashed_string& fieldName, uint32 element = 0 )
            {
                IShaderResourceSink* const pSink = IShaderResourceSink::getTarget().get();
                if ( pSink != nullptr && pDevice != nullptr )
                    pSink->onShaderTextureIndex( *pDevice, index, passName, fieldName, element );
            }
            /** @brief 버퍼 번호를 알립니다(텍스처 쪽과 같다). */
            static void reportIndex( const IRHIDevice* pDevice, const hashed_string& passName, RHIBufferSRVIndex index, const hashed_string& fieldName, uint32 element = 0 )
            {
                IShaderResourceSink* const pSink = IShaderResourceSink::getTarget().get();
                if ( pSink != nullptr && pDevice != nullptr )
                    pSink->onShaderBufferIndex( *pDevice, index, passName, fieldName, element );
            }

            /**
             * @brief 1) 엔진 상수 버퍼 하나의 바이트를 @p plan 대로 @p outBytes 에 만듭니다. 배치가 슬롯보다 크면 알리고 false 입니다.
             * @details 크기 · 멤버 키 · 자동 인덱스 키는 모두 레이아웃 빌드 때 미리 계산해 뒀다(ShaderBindingLayout::computeBindPlan). 명시 값이 없고
             *          bindless 번호 칸(`shaderslot::BindlessIndexField::tryParse`)이면 레지스트리에서 텍스처 · 버퍼 bindless 인덱스를 채운다. 해결에 실패해도 그 멤버는 반드시 INVALID(0xFFFFFFFF)로
             *          채운다 — 0 으로 두면 셰이더가 힙 0번을 잘못 읽는다(InstanceData::loadWorld / Bindless::sampleIndex 는 kInvalidIndex 비교로 폴백).
             */
            static bool fillEngineConstantBuffer( const ShaderEngineCbPlan& plan, const FrameResourceRegistry& registry, const EngineConstantValues& values,
                                                  const IRHIDevice* pReportDevice, const hashed_string& passName, EngineConstantRing::SlotBytes& outBytes,
                                                  optional<EngineTextureRole> skipAutoIndexTexture = nullopt )
            {
                SW_PROFILE_SCOPE( "RT.Bind.fillEngineCB" ); // 슬롯 0 채움 + 멤버마다 이름 조회(PassCB 해시 · 올리기 둘 다 여기를 지난다)
                const uint32 alignedSize = MathUtil::align( plan._size, kEngineConstantAlignment );
                // 슬롯은 EngineConstantRing::kSlotBytes 로 만들었다 — 레이아웃이 더 크면 슬롯 뒤를 쓰게 되므로 올리지 않고 알린다(GL 은 GL_INVALID_VALUE, 다른 백엔드는 조용히 넘쳤다).
                if ( alignedSize > EngineConstantRing::kSlotBytes )
                {
                    SW_LOG_ERROR_ONCE_ID( "ShaderParameterBinder.EnginePassCBLayoutBytes", "An engine constant buffer layout is %# bytes but an engine constant slot holds %# - raise EngineConstantRing::kSlotBytes", alignedSize, EngineConstantRing::kSlotBytes );
                    return false;
                }
                outBytes._size = alignedSize;
                const span<uint8> cbBytes{ outBytes._arrByte, alignedSize };

                for ( const ShaderEngineCbPlan::Member& member : plan._listMember )
                {
                    uint32       valueSize = 0;
                    const uint8* pValue    = values.find( member._valueKey, valueSize );
                    uint32       autoIndex = kInvalidDescriptorIndex;
                    const bool   bNoValue  = pValue == nullptr || valueSize == 0;
                    if ( bNoValue && member.isAutoIndex() )
                    {
                        if ( member._autoIndexTexture.has_value() )
                        {
                            if ( skipAutoIndexTexture.has_value() && *member._autoIndexTexture == *skipAutoIndexTexture )
                                continue; // 셰이더가 이 칸을 읽지 않는다(부르는 쪽이 루트 상수로 싣는다) — 비교용 바이트에서 뺀다

                            const RHITextureSRVIndex textureIndex = registry.getTexture( *member._autoIndexTexture )._srv; // 등록하지 않은 역할은 무효 번호다
                            reportIndex( pReportDevice, passName, textureIndex, member._valueKey );
                            autoIndex = textureIndex;
                        }
                        else
                        {
                            const RHIBufferSRVIndex bufferIndex = registry.getBuffer( *member._autoIndexBuffer )._index;
                            reportIndex( pReportDevice, passName, bufferIndex, member._valueKey );
                            autoIndex = bufferIndex;
                        }
                        pValue    = reinterpret_cast<const uint8*>( &autoIndex );
                        valueSize = sizeof( autoIndex );
                    }

                    if ( pValue == nullptr || valueSize == 0 )
                        continue;
                    const uint32 writeSize = MathUtil::min( valueSize, member._size );
                    if ( member._offset + writeSize <= cbBytes.size() )
                        Memory::copy( cbBytes.data() + member._offset, pValue, writeSize );
                }
                return true;
            }

            /** @brief 상수 버퍼 하나를 올린 바이트 수를 버퍼 종류마다 셉니다(`RT.Bind.cbUploadBytes.*`). 카운터 이름은 부르는 자리마다 하나라 종류마다 줄이 따로다. */
            static void recordConstantBufferUpload( EngineConstantBuffer buffer, uint32 byteCount )
            {
                switch ( buffer )
                {
                    case EngineConstantBuffer::Pass:
                        SW_PROFILE_COUNT( "RT.Bind.cbUploadBytes.Pass", byteCount );
                        break;
                    case EngineConstantBuffer::View:
                        SW_PROFILE_COUNT( "RT.Bind.cbUploadBytes.View", byteCount );
                        break;
                    case EngineConstantBuffer::Frame:
                        SW_PROFILE_COUNT( "RT.Bind.cbUploadBytes.Frame", byteCount );
                        break;
                    case EngineConstantBuffer::Count:
                        break;
                }
            }

            /** @brief 엔진 상수 버퍼마다의 선언 이름(`shaderslot::kArrEngineConstantBuffer`)을 intern 한 표입니다. 부르는 쪽이 한 번만 만든다. */
            static EnumArray<EngineConstantBuffer, hashed_string> makeEngineCbNames()
            {
                EnumArray<EngineConstantBuffer, hashed_string> arrName;
                for ( const EngineConstantBuffer buffer : EnumRange<EngineConstantBuffer>{} )
                {
                    arrName[buffer] = hashed_string{ shaderslot::kArrEngineConstantBuffer[buffer]._pName };
                }
                return arrName;
            }

            /**
             * @brief 2) 예약 CB 를 기준 슬롯 번호로 겁니다(b0 PassCB · b1 MaterialCB · b3 ViewCB · b4 FrameCB — binding_slots.hlsli). 셰이더가 읽는 버퍼만 레이아웃에 있다.
             * @details 리플렉션이 주는 `_registerIndex` 는 백엔드마다 뜻이 다를 수 있다(세트 · 시프트 규약). 그대로 넘기면 한 CB 가 다른 CB 자리를
             *          덮어쓰거나 어느 슬롯에도 안 걸리는데, 같은 UNIFORM_BUFFER 라 검증 에러도 안 난다. 텍스처 · 구조버퍼는 3) 의 표가 맡는다.
             */
            static void bindReservedConstantBuffers( IRHIPassCommandList& cmd, const ShaderBindingLayout& layout, const ShaderParameterBinder::EngineConstantBufferSlots& engineBuffers,
                                                     RHIBufferSRVIndex materialCb, const IRHIDevice& device, const hashed_string& passName )
            {
                // 이 함수는 드로우마다 불린다. 리터럴이라도 hashed_string 을 여기서 만들면 드로우마다
                // 전역 레지스트리 intern(FNV + 샤드 뮤텍스)이 붙는다. 함수 지역 static 으로 한 번만 만든다.
                // 엔진 버퍼의 이름 · 레지스터는 kArrEngineConstantBuffer 한 표에서 온다.
                static const hashed_string                                  s_materialCbName{ shaderslot::cbname::kMaterial };
                static const EnumArray<EngineConstantBuffer, hashed_string> s_arrEngineCbName = makeEngineCbNames();
                auto                                                        bindReserved      = [&]( const ShaderBindingSlot& slot, RHIBufferSRVIndex index, uint32 registerSlot )
                {
                    reportIndex( &device, passName, index, slot._name );
                    if ( index != kInvalidDescriptorIndex )
                        cmd.bindConstantBuffer( index, registerSlot );
                };
                for ( const ShaderBindingSlot& slot : layout.getSlots() )
                {
                    if ( slot._type != ShaderBindingType::ConstantBuffer )
                        continue;
                    if ( slot._name == s_materialCbName )
                    {
                        bindReserved( slot, materialCb, shaderslot::kMaterialConstantBuffer );
                        continue;
                    }
                    for ( const EngineConstantBuffer buffer : EnumRange<EngineConstantBuffer>{} )
                    {
                        if ( slot._name == s_arrEngineCbName[buffer] )
                            bindReserved( slot, engineBuffers._arrIndex[buffer], shaderslot::kArrEngineConstantBuffer[buffer]._slot );
                    }
                }
            }

            /**
             * @brief 머티리얼 텍스처 인덱스를 알리고, 에뮬 백엔드(DX11 · GL)면 t16..t31 에 서수대로 겁니다.
             * @details 네이티브 bindless 백엔드는 인덱스가 이미 MaterialCB 에 있어 걸 필요가 없지만, 같은 번호가 머티리얼 데이터에 들어가 있어 네 백엔드 모두 알린다.
             *          씬 배치는 네이티브에서 칸이 비어 있어 nullptr 을 넘기고, 사본을 배치에 얹는 자리(`GPUScene::upload`)가 알린다.
             */
            static void bindMaterialTextures( IRHIPassCommandList& cmd, bool bNativeBindless, const RHITextureSRVIndex* pMaterialTextureSRV, const IRHIDevice& device,
                                              const hashed_string& passName )
            {
                if ( pMaterialTextureSRV == nullptr )
                    return;
                static const hashed_string s_materialTextureName{ "MaterialTexture" };
                for ( uint32 textureIndex = 0; textureIndex < shaderslot::kMaterialTextureCount; ++textureIndex )
                {
                    reportIndex( &device, passName, pMaterialTextureSRV[textureIndex], s_materialTextureName, textureIndex );
                }
                if ( bNativeBindless )
                    return;
                for ( uint32 textureIndex = 0; textureIndex < shaderslot::kMaterialTextureCount; ++textureIndex )
                {
                    if ( pMaterialTextureSRV[textureIndex] != kInvalidDescriptorIndex )
                        (void)cmd.bindTextureParameter( RHITextureParameter::makeMaterialSlot( textureIndex ), pMaterialTextureSRV[textureIndex] ); // 서수는 이미 머티리얼 데이터에 있다
                }
            }

            /**
             * @brief 3) 셰이더가 선언한 엔진 구조 버퍼를 레이아웃이 미리 계산한 레지스트리 키로 겁니다.
             * @details 구조버퍼(인스턴스 t4, 머티리얼 데이터 t5 …)는 리플렉션이 준 슬롯에 네 백엔드가 각자의 방식으로 건다. DX12 디스크립터 테이블,
             *          Vulkan 슬롯 세트, DX11 SRV 슬롯, GL SSBO. 드로우별로 바뀌는 데이터는 이 버퍼 안의 원소라 바인딩 자체는 패스 · 배치마다 한 번이다.
             *          텍스처는 목록에 없다. 네이티브는 번호가 CB 에 있고, 에뮬 칸은 `FrameGraphExecutor::bindEngineTextures` · `bindMaterialTextures` 가 건다.
             */
            static void bindRegisteredResources( IRHIPassCommandList& cmd, const ShaderBindingLayout& layout, const FrameResourceRegistry& registry,
                                                 const IRHIDevice& device, const hashed_string& passName )
            {
                for ( const ShaderBindingLayout::ResourceBindOp& bind : layout.getResourceBindOps() )
                {
                    const FrameResourceRegistry::Buffer& buffer = registry.getBuffer( bind._buffer );
                    if ( buffer._index != kInvalidDescriptorIndex )
                    {
                        reportIndex( &device, passName, buffer._index, bind._lookupKey );
                        if ( IShaderResourceSink* const pSink = IShaderResourceSink::getTarget().get() )
                            pSink->onShaderElementSize( device, buffer._index, bind._elementStride, passName, bind._lookupKey );
                        cmd.bindStructuredBuffer( buffer._index, bind._registerIndex );
                    }
                }
            }
        };
    } // namespace

    RHIBufferSRVIndex ShaderParameterBinder::resolveSharedConstantBuffer( IRHIPassCommandList& cmd, EngineConstantBuffer buffer, const ShaderEngineCbPlan& plan, uint64 tableKey,
                                                                          const FrameResourceRegistry& registry, const EngineConstantValues& values,
                                                                          SharedConstantBufferTable& table, EngineConstantRing& ring, const hashed_string& passName )
    {
        using Internal = ShaderParameterBinderInternal;
        SW_ASSERT( buffer != EngineConstantBuffer::Pass );
        if ( plan.isEmpty() )
            return kInvalidDescriptorIndex;
        // 이 버퍼의 칸을 올린 뒤로 고쳐 쓰지 않은 패스는 올린 것과 같은 바이트를 낸다 — 채워서 견주지 않고 그 슬롯을 건다. 패스마다 두 버퍼를 다시 채우던 비용이 뷰 · 프레임에 한 번이 된다.
        // 번호 칸이 있는 배치는 레지스트리(패스마다 다르다)도 바이트에 들어 값 번호만으로는 같다고 할 수 없다 — 아래 채우는 길로 간다.
        const uint32 valuesVersion = values.getVersion( buffer );
        if ( plan._bHasIndexField == false )
        {
            const optional<SharedConstantBufferTable::Entry> uploaded = table.find( tableKey );
            if ( uploaded.has_value() && uploaded->_valuesVersion == valuesVersion )
                return uploaded->_index;
        }
        EngineConstantRing::SlotBytes bytes;
        if ( Internal::fillEngineConstantBuffer( plan, registry, values, nullptr, passName, bytes ) == false )
            return kInvalidDescriptorIndex;
        const uint64 bytesHash = Hash::compute( bytes._arrByte, bytes._size );

        const SharedConstantBufferTable::Entry entry = table.getOrCreate( tableKey, [&]
        {
            SharedConstantBufferTable::Entry made{};
            const EngineConstantRing::Slot   slot = ring.allocate();
            made._index                           = slot._index;
            countConstantBufferAllocation( buffer );
            Internal::recordConstantBufferUpload( buffer, bytes._size );
            cmd.updateConstantBufferSlice( slot._range, bytes._arrByte, bytes._size );
            made._bytesHash     = bytesHash;
            made._valuesVersion = valuesVersion;
            return made;
        } );
        // 같은 배치에서 다른 바이트 — 이 패스가 뷰 · 프레임 칸을 고쳐 썼다. 한 번 올린 버퍼라 이 패스의 값은 셰이더에 닿지 않는다.
        if ( entry._index != kInvalidDescriptorIndex && entry._bytesHash != bytesHash )
        {
            SW_LOG_ERROR_ONCE_ID( "ShaderParameterBinder.SharedConstantBufferRewritten",
                                  "Pass '%#' wrote a %# value that differs from the copy uploaded once for this view/frame - the pass value is not seen; move that field to PassCB (binding.hlsli, EngineConstantInfo::getBuffer)",
                                  passName.c_str(), shaderslot::kArrEngineConstantBuffer[buffer]._pName );
        }
        return entry._index;
    }

    void ShaderParameterBinder::countConstantBufferAllocation( EngineConstantBuffer buffer )
    {
        switch ( buffer )
        {
            case EngineConstantBuffer::Pass:
                SW_PROFILE_COUNT( "RT.Bind.cbAcquires.Pass", 1 );
                break;
            case EngineConstantBuffer::View:
                SW_PROFILE_COUNT( "RT.Bind.cbAcquires.View", 1 );
                break;
            case EngineConstantBuffer::Frame:
                SW_PROFILE_COUNT( "RT.Bind.cbAcquires.Frame", 1 );
                break;
            case EngineConstantBuffer::Count:
                break;
        }
    }

    uint64 ShaderParameterBinder::hashPassConstantBuffer( const ShaderEngineCbPlan& plan, const FrameResourceRegistry& registry, const EngineConstantValues& values,
                                                          optional<EngineTextureRole> skipAutoIndexTexture, const IRHIDevice& device, const hashed_string& passName,
                                                          EngineConstantRing::SlotBytes& outBytes )
    {
        using Internal = ShaderParameterBinderInternal;
        if ( plan.isEmpty() || Internal::fillEngineConstantBuffer( plan, registry, values, &device, passName, outBytes, skipAutoIndexTexture ) == false )
            return plan._layoutHash; // 읽는 칸이 없거나 올리지 못하는 배치다 — 배치만 같으면 같은 칸이다
        // 뺀 칸이 있는 셈과 없는 셈이 같은 해시로 겹치지 않게 뺀 역할도 섞는다(뺀 자리는 0 이라 번호 0 과 구별되지 않는다).
        const uint64 skipKey = skipAutoIndexTexture.has_value() ? static_cast<uint64>( *skipAutoIndexTexture ) + 1u : 0u;
        return Hash::compute<HashAlgorithm::Local>( Hash::compute<HashAlgorithm::Local>( plan._layoutHash, skipKey ), Hash::compute<HashAlgorithm::Local>( static_cast<const uint8*>( outBytes._arrByte ), static_cast<size_t>( outBytes._size ) ) );
    }

    void ShaderParameterBinder::bindGraphics( IRHIPassCommandList&                 cmd,
                                              const ShaderBindingLayout&           layout,
                                              const FrameResourceRegistry&         registry,
                                              const EngineConstantBufferSlots&     engineBuffers,
                                              RHIBufferSRVIndex                    materialCb,
                                              bool                                 bNativeBindless,
                                              const IRHIDevice&                    device,
                                              const hashed_string&                 passName,
                                              const RHITextureSRVIndex*            pMaterialTextureSRV,
                                              const EngineConstantRing::SlotBytes* pPassBytes,
                                              bool                                 bResourcesUpToDate )
    {
        using Internal = ShaderParameterBinderInternal;
        if ( layout.isEmpty() )
            return;

        // 1) PassCB 는 부르는 쪽이 바이트를 줄 때만 올린다. 배치마다 바뀌는 값은 루트 상수로 나가므로(binding.hlsli) 한 패스의 두 번째 드로우부터는
        //    늘 바이트 없이 온다. ViewCB · FrameCB 는 이미 올라갔다.
        const bool bUploadEngineCb = pPassBytes != nullptr && pPassBytes->_size > 0 && engineBuffers._passSlice._buffer != nullptr;
        if ( bUploadEngineCb )
        {
            Internal::recordConstantBufferUpload( EngineConstantBuffer::Pass, pPassBytes->_size );
            cmd.updateConstantBufferSlice( engineBuffers._passSlice, pPassBytes->_arrByte, pPassBytes->_size );
        }
        Internal::bindReservedConstantBuffers( cmd, layout, engineBuffers, materialCb, device, passName );
        Internal::bindMaterialTextures( cmd, bNativeBindless, pMaterialTextureSRV, device, passName );

        // 3) 등록 내용이 그대로면 이미 걸린 것과 같은 자원을 다시 거는 셈이라 건너뛴다(같은 패스 안의 두 번째
        //    드로우부터가 대부분 그렇다). 백엔드도 값이 같으면 더럽힘 표시를 안 하지만, 여기서 끊으면
        //    레지스트리 조회 자체가 사라진다. PSO 가 바뀌면 백엔드가 슬롯 상태를 비우므로 그때는 다시 건다.
        if ( bResourcesUpToDate )
            return;
        Internal::bindRegisteredResources( cmd, layout, registry, device, passName );
    }
} // namespace sw

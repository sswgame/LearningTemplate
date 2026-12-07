#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Graphics/Shader/Reflection/ShaderReflectionUtil.h"

namespace sw
{
    namespace
    {
        struct ShaderReflectionSPIRVInternal
        {
            static constexpr size_t kHeaderBytes = 20; ///< 모듈 머리 다섯 낱말(매직 · 판 · 생성기 · 번호 상한 · 예약)

            struct SPIRVType
            {
                enum class Kind : uint8
                {
                    Unknown,
                    Bool,
                    Int,
                    Uint,
                    Float,
                    Vector,
                    Matrix,
                    Struct,
                    Pointer,
                    Image,
                    Sampler,
                    SampledImage,
                    Array,       ///< OpTypeArray. _subTypeID 원소, _count 길이(상수 id 를 풀어 둔 값), _arrayStride
                    RuntimeArray ///< OpTypeRuntimeArray. 무제한 배열(bindless `T name[]`)
                };

                Kind              _kind  = Kind::Unknown;
                uint32            _width = 32;
                uint32            _count{ 0 };
                uint32            _subTypeID{ 0 };
                SPIRVStorageClass _storageClass{ SPIRVStorageClass::UniformConstant };
                vector<uint32>    _listMemberTypeID;
                uint32            _arrayStride{ 0 };
            };

            /** @brief OpVariable 하나입니다. */
            struct SPIRVVariable
            {
                SPIRVStorageClass _storageClass{ SPIRVStorageClass::UniformConstant };
                uint32            _typeID{ 0 };
            };

            /** @brief 바인딩 한 자리의 이름 · 공간 · 번호입니다. */
            struct BindingSlot
            {
                string _name;
                uint32 _space{ 0 };
                uint32 _bindPoint{ 0 };
            };

            /** @brief 명령어를 한 번 훑어 모은 이름 · 데코레이션 · 타입 · 변수 표입니다. 리플렉션 단계는 이것만 읽습니다. */
            struct SPIRVModule
            {
                unordered_map<uint32, string>                        _mapName;
                unordered_map<uint32, unordered_map<uint32, string>> _mapMemberName;
                unordered_map<uint32, uint32>                        _mapBinding;
                unordered_map<uint32, uint32>                        _mapDescriptorSet;
                unordered_map<uint32, uint32>                        _mapLocation; ///< OpDecorate Location. 정점 입력 변수
                RHIThreadGroupSize                                   _groupSize{}; ///< OpExecutionMode LocalSize(컴퓨트)
                SPIRVExecutionModel                                  _executionModel{ static_cast<SPIRVExecutionModel>( static_cast<uint32>( constant::invalid_index::kUint32 ) ) };
                unordered_map<uint32, uint32>                        _mapArrayStride;
                unordered_map<uint32, uint32>                        _mapConstantValue;      ///< OpConstant(32비트 정수). 배열 길이 해석용
                unordered_set<uint32>                                _uniqueBufferBlockType; ///< BufferBlock 데코레이션이 붙은 구조체 타입 id
                unordered_map<uint32, unordered_map<uint32, uint32>> _mapMemberOffset;
                unordered_map<uint32, SPIRVType>                     _mapType;
                unordered_map<uint32, SPIRVVariable>                 _mapVariable;

                /**
                 * @brief 변수의 포인터 → 배열(무제한/고정) → 구조체 순으로 벗겨 "블록 구조체" 타입 id 를 반환합니다.
                 * @details bindless `ConstantBuffer<T> name[]` 는 Uniform 포인터 → OpTypeRuntimeArray → Block 구조체다.
                 *          @p outIsArray 는 무제한/고정 배열이었으면 true 다(bindCount 0 으로 보고한다).
                 */
                uint32 resolveBlockStruct( uint32 pointerTypeID, bool& outIsArray ) const
                {
                    outIsArray         = false;
                    auto pointerTypeIt = _mapType.find( pointerTypeID );
                    if ( pointerTypeIt == _mapType.end() || pointerTypeIt->second._kind != SPIRVType::Kind::Pointer )
                        return 0;
                    uint32 typeID = pointerTypeIt->second._subTypeID;
                    for ( uint32 depth = 0; depth < 2; ++depth )
                    {
                        auto it = _mapType.find( typeID );
                        if ( it == _mapType.end() )
                            return 0;
                        if ( it->second._kind == SPIRVType::Kind::RuntimeArray || it->second._kind == SPIRVType::Kind::Array )
                        {
                            outIsArray = true;
                            typeID     = it->second._subTypeID;
                            continue;
                        }
                        break;
                    }
                    return typeID;
                }

                /** @brief 그 id 가 구조체 타입이면 그 타입입니다. 아니면 nullptr 입니다. */
                const SPIRVType* findStructType( uint32 typeID ) const
                {
                    auto it = _mapType.find( typeID );
                    return ( it != _mapType.end() && it->second._kind == SPIRVType::Kind::Struct ) ? &it->second : nullptr;
                }

                /** @brief 구조체 멤버들을 CB 멤버 표에 넣습니다(@p baseOffset 은 감싼 구조체 안에서의 시작 오프셋입니다). */
                void appendStructMembers( uint32 structTypeID, uint32 baseOffset, ShaderBufferInfo& outBuffer )
                {
                    const SPIRVType* pStruct = findStructType( structTypeID );
                    if ( pStruct == nullptr )
                        return;
                    const auto& memberNameMap   = _mapMemberName[structTypeID];
                    const auto& memberOffsetMap = _mapMemberOffset[structTypeID];

                    uint32 memberIndex{ 0 };
                    for ( uint32 memberTypeID : pStruct->_listMemberTypeID )
                    {
                        ShaderVariableInfo varInfo{};
                        auto               mNameIt = memberNameMap.find( memberIndex );
                        if ( mNameIt != memberNameMap.end() )
                        {
                            varInfo._name = mNameIt->second;
                        }
                        else
                        {
                            StringBuilder<constant::buffer::kMax32> nameBuilder;
                            nameBuilder.appendFormat( "member_%#", memberIndex );
                            varInfo._name = string( nameBuilder.view() );
                        }

                        auto mOffIt     = memberOffsetMap.find( memberIndex );
                        varInfo._offset = baseOffset + ( ( mOffIt != memberOffsetMap.end() ) ? mOffIt->second : 0 );
                        varInfo._type   = resolveSPIRVTypeName( memberTypeID, _mapType, varInfo._size, varInfo._scalar, 0 );

                        outBuffer._listVariable.push_back( varInfo );
                        outBuffer._totalSize = MathUtil::max( outBuffer._totalSize, varInfo._offset + varInfo._size );
                        ++memberIndex;
                    }
                }

                /** @brief 진짜 cbuffer(Uniform 저장 클래스) 하나를 CB 레이아웃(멤버 오프셋 포함)으로 냅니다. */
                void appendConstantBuffer( const BindingSlot& slot, uint32 blockTypeID, ShaderReflectionData& outData )
                {
                    ShaderBufferInfo bufferInfo{};
                    bufferInfo._name          = slot._name;
                    bufferInfo._registerSpace = slot._space;
                    bufferInfo._bindPoint     = slot._bindPoint;
                    bufferInfo._totalSize     = 0;

                    const SPIRVType* pBlock = findStructType( blockTypeID );
                    if ( pBlock != nullptr )
                    {
                        // 엔진 cbuffer 는 맨 필드지만, `cbuffer { name_t x; }` 처럼 구조체 하나로 감싼 cbuffer 는 블록 멤버가
                        // 구조체 하나다. 엔진과 머티리얼 패커는 필드 이름으로 찾으므로 한 겹 벗긴다(DX 리플렉터와 같은 규칙).
                        const auto&  listMember = pBlock->_listMemberTypeID;
                        const uint32 innerID    = ( listMember.size() == 1 && findStructType( listMember[0] ) != nullptr ) ? listMember[0] : 0;
                        if ( innerID != 0 )
                        {
                            const auto&  offsetMap  = _mapMemberOffset[blockTypeID];
                            const auto   offIt      = offsetMap.find( 0u ); // 키가 uint32 다. 부호 있는 리터럴이면 이종 키 오버로드로 샌다
                            const uint32 baseOffset = ( offIt != offsetMap.end() ) ? offIt->second : 0;
                            appendStructMembers( innerID, baseOffset, bufferInfo );
                        }
                        else
                        {
                            appendStructMembers( blockTypeID, 0, bufferInfo );
                        }
                        bufferInfo._totalSize = MathUtil::align( bufferInfo._totalSize, 256u );
                    }

                    outData._listConstantBuffer.push_back( std::move( bufferInfo ) );
                }

                /**
                 * @brief StructuredBuffer<T> 의 원소 레이아웃을 냅니다.
                 * @details 블록 { T arr[] } 의 멤버 0 이 (런타임)배열이고 원소가 구조체면 그 필드들을 원소 레이아웃으로 낸다.
                 *          stride 는 배열 타입의 ArrayStride 다(std430: 예 float4+float+uint = 32).
                 */
                void appendStructuredElement( const BindingSlot& slot, uint32 blockTypeID, ShaderReflectionData& outData )
                {
                    const SPIRVType* pBlock = findStructType( blockTypeID );
                    if ( pBlock == nullptr || pBlock->_listMemberTypeID.size() != 1 )
                        return;
                    auto       arrIt  = _mapType.find( pBlock->_listMemberTypeID[0] );
                    const bool bArray = arrIt != _mapType.end() &&
                                        ( arrIt->second._kind == SPIRVType::Kind::RuntimeArray || arrIt->second._kind == SPIRVType::Kind::Array );
                    if ( bArray == false || findStructType( arrIt->second._subTypeID ) == nullptr )
                        return;
                    ShaderBufferInfo element{};
                    element._name          = slot._name;
                    element._registerSpace = slot._space;
                    element._bindPoint     = slot._bindPoint;
                    appendStructMembers( arrIt->second._subTypeID, 0, element );
                    element._totalSize = arrIt->second._arrayStride > 0 ? arrIt->second._arrayStride : element._totalSize;
                    if ( element._listVariable.empty() == false )
                        outData._listStructuredElement.push_back( std::move( element ) );
                }

                /**
                 * @brief 타입 @p typeID 의 Workgroup 바이트 수입니다. 배열은 길이 × 원소, 구조체는 멤버 합, 성분은 폭이다.
                 * @details Workgroup 은 명시 레이아웃이 없어 배치를 드라이버가 정한다. 채움 없는 자연 크기로 잰다(FXC · DXC 가 TGSM 32 KB 를 재는 방식과 같다).
                 */
                uint64 computeWorkgroupBytes( uint32 typeID, uint32 depth ) const
                {
                    const auto it = _mapType.find( typeID );
                    if ( it == _mapType.end() || depth > kMaxTypeDepth )
                        return 0;
                    const SPIRVType& type = it->second;
                    switch ( type._kind )
                    {
                        case SPIRVType::Kind::Bool:
                        {
                            return 4;
                        }
                        case SPIRVType::Kind::Int:
                        case SPIRVType::Kind::Uint:
                        case SPIRVType::Kind::Float:
                        {
                            return type._width / 8;
                        }
                        case SPIRVType::Kind::Vector:
                        case SPIRVType::Kind::Matrix:
                        case SPIRVType::Kind::Array:
                        {
                            return static_cast<uint64>( type._count ) * computeWorkgroupBytes( type._subTypeID, depth + 1 );
                        }
                        case SPIRVType::Kind::Struct:
                        {
                            uint64 total = 0;
                            for ( const uint32 memberTypeID : type._listMemberTypeID )
                            {
                                total += computeWorkgroupBytes( memberTypeID, depth + 1 );
                            }
                            return total;
                        }
                        case SPIRVType::Kind::Unknown:
                        case SPIRVType::Kind::Pointer:
                        case SPIRVType::Kind::Image:
                        case SPIRVType::Kind::Sampler:
                        case SPIRVType::Kind::SampledImage:
                        case SPIRVType::Kind::RuntimeArray:
                        {
                            break;
                        }
                    }
                    return 0;
                }

                /** @brief Workgroup 변수(HLSL groupshared)의 바이트 합입니다. 넘치면 uint32 상한으로 잘라 한도 대조가 늘 거절하게 한다. */
                uint32 computeGroupSharedBytes() const
                {
                    uint64 total = 0;
                    for ( const auto& [id, var] : _mapVariable )
                    {
                        if ( var._storageClass != SPIRVStorageClass::Workgroup )
                            continue;
                        const auto pointerIt = _mapType.find( var._typeID );
                        if ( pointerIt != _mapType.end() && pointerIt->second._kind == SPIRVType::Kind::Pointer )
                            total += computeWorkgroupBytes( pointerIt->second._subTypeID, 0 );
                    }
                    return static_cast<uint32>( MathUtil::min( total, static_cast<uint64>( std::numeric_limits<uint32>::max() ) ) );
                }

                /**
                 * @brief 푸시 상수 블록(PushConstant 저장 클래스)에서 마지막 멤버가 끝나는 바이트입니다. 없으면 0 입니다.
                 * @details Vulkan 의 루트 상수 블록(`SW_ROOT_CONSTANTS_END` 의 `[[vk::push_constant]] ConstantBuffer<...>`)이다. 바인딩 자리가 없어 CB 목록에 넣지 않는다.
                 */
                uint32 computePushConstantBytes()
                {
                    uint32 endBytes = 0;
                    for ( const auto& [id, var] : _mapVariable )
                    {
                        if ( var._storageClass != SPIRVStorageClass::PushConstant )
                            continue;
                        bool             bIsArray{ false };
                        ShaderBufferInfo block{};
                        appendStructMembers( resolveBlockStruct( var._typeID, bIsArray ), 0, block );
                        endBytes = MathUtil::max( endBytes, block._totalSize ); // 블록 크기를 올리기 전이라 멤버 offset + size 의 최댓값이다
                    }
                    return endBytes;
                }

                /** @brief 바인딩 종류를 가릅니다. SPIR-V 는 읽기 · 쓰기 구조버퍼를 모두 StorageBuffer 로 내 읽기 쪽(`StructuredBuffer`)으로 둔다 — WebGPU 는 번호 띠로 다시 가른다. */
                ShaderBindingKind classifyResource( const SPIRVVariable& var, uint32 blockTypeID, bool bIsStorageBuffer ) const
                {
                    if ( bIsStorageBuffer )
                        return ShaderBindingKind::StructuredBuffer;
                    if ( var._storageClass == SPIRVStorageClass::Uniform )
                        return ShaderBindingKind::ConstantBuffer;
                    if ( var._storageClass != SPIRVStorageClass::UniformConstant )
                        return ShaderBindingKind::Unknown;
                    // 포인터의 원소 타입으로 샘플러만 가른다. 배열(bindless)은 원소를 따라가서 본다. 모르면 텍스처다(옛 "TextureOrSampler").
                    auto pointeeIt = _mapType.find( blockTypeID );
                    if ( pointeeIt == _mapType.end() )
                        return ShaderBindingKind::Texture;
                    if ( pointeeIt->second._kind == SPIRVType::Kind::Sampler )
                        return ShaderBindingKind::Sampler;
                    if ( pointeeIt->second._kind == SPIRVType::Kind::Image && pointeeIt->second._count == 2 )
                        return ShaderBindingKind::RwTexture; // 스토리지 이미지(RWTexture2D)
                    return ShaderBindingKind::Texture;
                }

                /** @brief 바인딩 자리가 있는 변수 하나를 CB 레이아웃 · 구조화 원소 · 리소스 목록에 냅니다. */
                void reflectBoundVariable( uint32 id, const SPIRVVariable& var, uint32 bindPoint, ShaderReflectionData& outData )
                {
                    const auto  nameIt = _mapName.find( id );
                    const auto  setIt  = _mapDescriptorSet.find( id );
                    BindingSlot slot{};
                    if ( nameIt != _mapName.end() )
                    {
                        slot._name = nameIt->second;
                    }
                    else
                    {
                        StringBuilder<constant::buffer::kMax32> nameBuilder;
                        nameBuilder.appendFormat( "Resource_%#", id );
                        slot._name = string( nameBuilder.view() );
                    }
                    slot._space     = ( setIt != _mapDescriptorSet.end() ) ? setIt->second : 0;
                    slot._bindPoint = bindPoint;

                    bool         bIsArray{ false };
                    const uint32 blockTypeID = resolveBlockStruct( var._typeID, bIsArray );

                    // SSBO 는 SPIR-V 버전에 따라 두 가지로 표현된다. StorageBuffer 저장 클래스(1.4+ / Vulkan 1.1+
                    // 타깃)이거나, 구식으로는 Uniform 저장 클래스에 구조체 타입이 BufferBlock 으로 데코레이션된다.
                    // 둘 다 봐야 한다. 앞쪽만 보면 GL 용 SPIR-V 의 StructuredBuffer 가 상수버퍼로 분류돼, 바인더가 그것을 CB 슬롯으로
                    // 걸고 bindStructuredBuffer 는 부르지 않는다(GL 에서 인스턴스 행렬이 모두 0 으로 읽혀 메시가 하나도 안 그려진다).
                    const bool bBufferBlock = var._storageClass == SPIRVStorageClass::Uniform && blockTypeID != 0 &&
                                              _uniqueBufferBlockType.find( blockTypeID ) != _uniqueBufferBlockType.end();
                    const bool bIsStorageBuffer = var._storageClass == SPIRVStorageClass::StorageBuffer || bBufferBlock;

                    // 진짜 cbuffer(Uniform storage class)만 "CB 레이아웃(멤버 오프셋 포함)" 으로 채운다.
                    // StructuredBuffer/RWStructuredBuffer(StorageBuffer storage class)는 구조체 원소 타입을 똑같은
                    // 방식으로 반영하지만 실제 cbuffer 가 아니다. 여기 포함시키면 ShaderBindingLayout 이
                    // ConstantBuffer 종류의 "가짜 CB" 슬롯(멤버 이름이 원소 구조체 필드와 겹침)을 만들어
                    // 엔진 CB 버퍼에 엉뚱한 오프셋으로 값을 덮어쓸 수 있다. 아래가 StructuredBuffer 로 따로 분류한다.
                    if ( var._storageClass == SPIRVStorageClass::Uniform && bIsStorageBuffer == false )
                        appendConstantBuffer( slot, blockTypeID, outData );
                    if ( bIsStorageBuffer && blockTypeID != 0 )
                        appendStructuredElement( slot, blockTypeID, outData );

                    ShaderReflectedBinding res{};
                    res._name          = slot._name;
                    res._registerSpace = slot._space;
                    res._bindPoint     = slot._bindPoint;
                    res._bindCount     = bIsArray ? 0u : 1u; ///< 무제한 배열([])은 0. DX 리플렉션의 BindCount 와 같은 뜻
                    res._kind          = classifyResource( var, blockTypeID, bIsStorageBuffer );
                    outData._listResource.push_back( std::move( res ) );
                }

                /**
                 * @brief 정점 입력을 냅니다 — Input 저장 클래스에 Location 이 붙은 변수입니다.
                 * @details DXC 는 `in.var.<SEMANTIC>` 로 이름을 남기고 시스템 값(SV_VertexID 등)은 BuiltIn 이라 Location 이 없다.
                 */
                void appendVertexInputs( ShaderReflectionData& outData ) const
                {
                    for ( const auto& [id, var] : _mapVariable )
                    {
                        if ( var._storageClass != SPIRVStorageClass::Input )
                            continue;
                        auto locationIt = _mapLocation.find( id );
                        if ( locationIt == _mapLocation.end() )
                            continue;
                        string name;
                        auto   nameIt = _mapName.find( id );
                        if ( nameIt != _mapName.end() )
                            name = nameIt->second;
                        constexpr string_view kPrefix = "in.var.";
                        if ( StringUtil::startsWith( name, kPrefix ) )
                            name = name.substr( kPrefix.size() );

                        ShaderVertexInputInfo input{};
                        input._location   = locationIt->second;
                        size_t digitBegin = name.size();
                        while ( digitBegin > 0 && StringUtil::isDigitChar( name[digitBegin - 1] ) )
                        {
                            --digitBegin;
                        }
                        input._semantic      = name.substr( 0, digitBegin );
                        uint64 semanticIndex = 0;
                        if ( StringUtil::parseDecimalDigits( name.substr( digitBegin ), semanticIndex, std::numeric_limits<uint32>::max() ) ) // 숫자 꼬리가 없으면 0
                            input._semanticIndex = static_cast<uint32>( semanticIndex );
                        outData._listVertexInput.push_back( std::move( input ) );
                    }
                    VectorUtil::sort( outData._listVertexInput, []( const ShaderVertexInputInfo& lhs, const ShaderVertexInputInfo& rhs )
                    { return lhs._location < rhs._location; } );
                }
            };

            /** @brief 타입 사슬(벡터 → 성분, 배열 → 원소)을 따라가는 깊이의 상한입니다. 고리를 이룬 깨진 모듈에서 재귀가 스택을 넘기지 않게 한다. */
            static constexpr uint32 kMaxTypeDepth = 16;
            /** @brief 4 바이트 칸 하나로 읽는 성분의 비트 폭입니다. 다른 폭(16 · 64)의 성분은 수 종류를 `Unknown` 으로 낸다. */
            static constexpr uint32 kCellScalarBits = 32;

            /** @brief 타입 @p typeID 의 라벨(Float4 · Uint)입니다. 바이트 수는 @p outSize, 성분의 수 종류는 @p outScalar 에 씁니다(32 비트가 아닌 성분 · 구조체는 `Unknown`). */
            static string resolveSPIRVTypeName( uint32 typeID, const unordered_map<uint32, SPIRVType>& mapType, uint32& outSize, ShaderScalarKind& outScalar, uint32 depth )
            {
                auto it = mapType.find( typeID );
                if ( it == mapType.end() || depth > kMaxTypeDepth )
                {
                    outSize   = 4;
                    outScalar = ShaderScalarKind::Unknown;
                    return "Float";
                }

                const SPIRVType& spirvType = it->second;
                switch ( spirvType._kind )
                {
                    case SPIRVType::Kind::Bool:
                    {
                        outSize   = 4;
                        outScalar = ShaderScalarKind::Bool;
                        return "Bool";
                    }
                    case SPIRVType::Kind::Int:
                    {
                        outSize   = spirvType._width / 8;
                        outScalar = spirvType._width == kCellScalarBits ? ShaderScalarKind::Int : ShaderScalarKind::Unknown;
                        return ( spirvType._width == 64 ) ? "Int64" : ( spirvType._width == 16 ? "Int16" : "Int" );
                    }
                    case SPIRVType::Kind::Uint:
                    {
                        outSize   = spirvType._width / 8;
                        outScalar = spirvType._width == kCellScalarBits ? ShaderScalarKind::Uint : ShaderScalarKind::Unknown;
                        return ( spirvType._width == 64 ) ? "Uint64" : ( spirvType._width == 16 ? "Uint16" : "Uint" );
                    }
                    case SPIRVType::Kind::Float:
                    {
                        outSize   = spirvType._width / 8;
                        outScalar = spirvType._width == kCellScalarBits ? ShaderScalarKind::Float : ShaderScalarKind::Unknown;
                        return ( spirvType._width == 64 ) ? "Double" : "Float";
                    }
                    case SPIRVType::Kind::Vector:
                    {
                        uint32 subSize = 4;
                        string subName = resolveSPIRVTypeName( spirvType._subTypeID, mapType, subSize, outScalar, depth + 1 );
                        outSize        = subSize * spirvType._count;
                        StringBuilder<constant::buffer::kMax64> nameBuilder;
                        nameBuilder.appendFormat( "%#%#", subName, spirvType._count );
                        return string( nameBuilder.view() );
                    }
                    case SPIRVType::Kind::Matrix:
                    {
                        uint32 columnSize = 16;
                        resolveSPIRVTypeName( spirvType._subTypeID, mapType, columnSize, outScalar, depth + 1 );
                        outSize = columnSize * spirvType._count;
                        // DXC 는 HLSL `floatRxC` 를 C 성분 벡터 R 개(열)로 낸다. 열 수가 HLSL 행, 열 벡터의 성분 수가 HLSL 열이다(DX 리플렉터의 `Float{행}x{열}` 과 같은 이름).
                        // 열 수를 두 번 쓰면 정사각이 아닌 행렬(float4x3)의 이름이 `Float4x4` · `Float3x3` 이 되어 머티리얼 패커가 크기를 잘못 안다.
                        const auto   columnIt         = mapType.find( spirvType._subTypeID );
                        const uint32 columnComponents = ( columnIt != mapType.end() && columnIt->second._kind == SPIRVType::Kind::Vector ) ? columnIt->second._count : 1u;
                        if ( spirvType._count == 4 && columnComponents == 4 )
                            return "Float4x4";
                        StringBuilder<constant::buffer::kMax256> resultBuilder;
                        resultBuilder.appendFormat( "Float%#x%#", spirvType._count, columnComponents );
                        return string( resultBuilder.view() );
                    }
                    case SPIRVType::Kind::Array:
                    {
                        // 배열 크기 = (원소 수 - 1) * stride + 원소 크기(마지막 원소 뒤 패딩 없음. DX 리플렉션과 같은 규칙).
                        uint32       elementSize = 4;
                        const string elementName = resolveSPIRVTypeName( spirvType._subTypeID, mapType, elementSize, outScalar, depth + 1 );
                        const uint32 stride      = spirvType._arrayStride > 0 ? spirvType._arrayStride : elementSize;
                        outSize                  = spirvType._count > 0 ? ( spirvType._count - 1 ) * stride + elementSize : elementSize;
                        return elementName;
                    }
                    case SPIRVType::Kind::Unknown:
                    case SPIRVType::Kind::Struct:
                    case SPIRVType::Kind::Pointer:
                    case SPIRVType::Kind::Image:
                    case SPIRVType::Kind::Sampler:
                    case SPIRVType::Kind::SampledImage:
                    case SPIRVType::Kind::RuntimeArray:
                    {
                        outSize   = 4;
                        outScalar = ShaderScalarKind::Unknown;
                        return "Float";
                    }
                }
            }

            /** @brief 이름 · 데코레이션 명령어 하나를 표에 넣습니다. 그런 명령어가 아니면 false 입니다. */
            [[nodiscard]] static bool parseAnnotation( const uint32* pInst, uint32 wordCount, SPIRVOp opcode, SPIRVModule& module )
            {
                if ( opcode == SPIRVOp::EntryPoint && wordCount >= 3 )
                {
                    module._executionModel = static_cast<SPIRVExecutionModel>( pInst[1] );
                }
                else if ( opcode == SPIRVOp::ExecutionMode && wordCount >= 6 && static_cast<SPIRVExecutionMode>( pInst[2] ) == SPIRVExecutionMode::LocalSize )
                {
                    module._groupSize = RHIThreadGroupSize{ pInst[3], pInst[4], pInst[5] };
                }
                else if ( opcode == SPIRVOp::Name && wordCount >= 3 )
                {
                    const utf8*  pStr         = reinterpret_cast<const utf8*>( &pInst[2] );
                    const size_t maxLength    = static_cast<size_t>( wordCount - 2 ) * 4;
                    module._mapName[pInst[1]] = string( pStr, strnlen( pStr, maxLength ) );
                }
                else if ( opcode == SPIRVOp::MemberName && wordCount >= 4 )
                {
                    const utf8*  pStr                         = reinterpret_cast<const utf8*>( &pInst[3] );
                    const size_t maxLength                    = static_cast<size_t>( wordCount - 3 ) * 4;
                    module._mapMemberName[pInst[1]][pInst[2]] = string( pStr, strnlen( pStr, maxLength ) );
                }
                else if ( opcode == SPIRVOp::Decorate && wordCount >= 3 )
                {
                    const uint32          target     = pInst[1];
                    const SPIRVDecoration decoration = static_cast<SPIRVDecoration>( pInst[2] );
                    if ( decoration == SPIRVDecoration::Binding && wordCount >= 4 )
                        module._mapBinding[target] = pInst[3];
                    else if ( decoration == SPIRVDecoration::DescriptorSet && wordCount >= 4 )
                        module._mapDescriptorSet[target] = pInst[3];
                    else if ( decoration == SPIRVDecoration::ArrayStride && wordCount >= 4 )
                        module._mapArrayStride[target] = pInst[3];
                    else if ( decoration == SPIRVDecoration::BufferBlock )
                        module._uniqueBufferBlockType.insert( target );
                    else if ( decoration == SPIRVDecoration::Location && wordCount >= 4 )
                        module._mapLocation[target] = pInst[3];
                }
                else if ( opcode == SPIRVOp::MemberDecorate && wordCount >= 5 )
                {
                    if ( static_cast<SPIRVDecoration>( pInst[3] ) == SPIRVDecoration::Offset )
                        module._mapMemberOffset[pInst[1]][pInst[2]] = pInst[4];
                }
                else
                {
                    return false;
                }
                return true;
            }

            /** @brief 타입 · 상수 · 변수 명령어 하나를 표에 넣습니다. 모르는 명령어는 건너뜁니다. */
            static void parseTypeOrValue( const uint32* pInst, uint32 wordCount, SPIRVOp opcode, SPIRVModule& module )
            {
                using Kind                                = SPIRVType::Kind;
                unordered_map<uint32, SPIRVType>& mapType = module._mapType;
                if ( opcode == SPIRVOp::TypeBool && wordCount >= 2 )
                {
                    mapType[pInst[1]] = SPIRVType{ Kind::Bool, 32, 1, 0, SPIRVStorageClass::UniformConstant, {}, 0 };
                }
                else if ( opcode == SPIRVOp::TypeInt && wordCount >= 4 )
                {
                    // 결과, 폭, 부호(0 이면 부호 없음).
                    mapType[pInst[1]] = SPIRVType{ pInst[3] != 0 ? Kind::Int : Kind::Uint, pInst[2], 1, 0, SPIRVStorageClass::UniformConstant, {}, 0 };
                }
                else if ( opcode == SPIRVOp::TypeFloat && wordCount >= 3 )
                {
                    mapType[pInst[1]] = SPIRVType{ Kind::Float, pInst[2], 1, 0, SPIRVStorageClass::UniformConstant, {}, 0 };
                }
                else if ( opcode == SPIRVOp::TypeVector && wordCount >= 4 )
                {
                    // 결과, 성분 타입, 성분 수.
                    mapType[pInst[1]] = SPIRVType{ Kind::Vector, 32, pInst[3], pInst[2], SPIRVStorageClass::UniformConstant, {}, 0 };
                }
                else if ( opcode == SPIRVOp::TypeMatrix && wordCount >= 4 )
                {
                    // 결과, 열 타입, 열 수.
                    mapType[pInst[1]] = SPIRVType{ Kind::Matrix, 32, pInst[3], pInst[2], SPIRVStorageClass::UniformConstant, {}, 0 };
                }
                else if ( opcode == SPIRVOp::TypeImage && wordCount >= 2 )
                {
                    // OpTypeImage: result, sampled type, Dim, Depth, Arrayed, MS, Sampled(1 = 샘플, 2 = 스토리지), Format.
                    // Sampled 를 _count 에 담아 두면 리소스 분류가 RWTexture(스토리지 이미지)를 가릴 수 있다.
                    const uint32 sampled = wordCount >= 8 ? pInst[7] : 0;
                    mapType[pInst[1]]    = SPIRVType{ Kind::Image, 0, sampled, 0, SPIRVStorageClass::UniformConstant, {}, 0 };
                }
                else if ( opcode == SPIRVOp::TypeSampler && wordCount >= 2 )
                {
                    mapType[pInst[1]] = SPIRVType{ Kind::Sampler, 0, 0, 0, SPIRVStorageClass::UniformConstant, {}, 0 };
                }
                else if ( opcode == SPIRVOp::TypeSampledImage && wordCount >= 2 )
                {
                    mapType[pInst[1]] = SPIRVType{ Kind::SampledImage, 0, 0, 0, SPIRVStorageClass::UniformConstant, {}, 0 };
                }
                else if ( opcode == SPIRVOp::TypeArray && wordCount >= 4 )
                {
                    // 결과, 원소 타입, 길이 상수 id.
                    const auto   lengthIt = module._mapConstantValue.find( pInst[3] );
                    const uint32 length   = ( lengthIt != module._mapConstantValue.end() ) ? lengthIt->second : 0;
                    mapType[pInst[1]]     = SPIRVType{ Kind::Array, 0, length, pInst[2], SPIRVStorageClass::UniformConstant, {}, 0 };
                }
                else if ( opcode == SPIRVOp::TypeRuntimeArray && wordCount >= 3 )
                {
                    mapType[pInst[1]] = SPIRVType{ Kind::RuntimeArray, 0, 0, pInst[2], SPIRVStorageClass::UniformConstant, {}, 0 };
                }
                else if ( opcode == SPIRVOp::TypeStruct && wordCount >= 2 )
                {
                    SPIRVType st{ Kind::Struct, 0, 0, 0, SPIRVStorageClass::UniformConstant, {}, 0 };
                    for ( uint32 wordIndex = 2; wordIndex < wordCount; ++wordIndex )
                    {
                        st._listMemberTypeID.push_back( pInst[wordIndex] );
                    }
                    mapType[pInst[1]] = std::move( st );
                }
                else if ( opcode == SPIRVOp::TypePointer && wordCount >= 4 )
                {
                    // 결과, 저장 클래스, 가리키는 타입.
                    mapType[pInst[1]] = SPIRVType{ Kind::Pointer, 0, 0, pInst[3], static_cast<SPIRVStorageClass>( pInst[2] ), {}, 0 };
                }
                else if ( opcode == SPIRVOp::Constant && wordCount >= 4 )
                {
                    // 32비트 정수 상수만(배열 길이). 타입 확인은 생략한다. 길이 id 로 조회할 때만 쓴다.
                    module._mapConstantValue[pInst[2]] = pInst[3];
                }
                else if ( opcode == SPIRVOp::Variable && wordCount >= 4 )
                {
                    // 결과 타입, 결과 id, 저장 클래스.
                    module._mapVariable[pInst[2]] = SPIRVVariable{ static_cast<SPIRVStorageClass>( pInst[3] ), pInst[1] };
                }
            }

            /**
             * @brief capability 를 장치 기능으로 옮깁니다. Vulkan 명세 부록 "SPIR-V Capabilities" 표다(https://docs.vulkan.org/spec/latest/appendices/spirvenv.html).
             * @details 표에 없는 capability 는 기능이 필요 없다(코어 · ShaderNonUniform 처럼 1.2 코어인 것).
             */
            static bool findCapabilityFeature( SPIRVCapability capability, RHIDeviceFeature& outFeature )
            {
                struct Pair
                {
                    SPIRVCapability  _capability;
                    RHIDeviceFeature _feature;
                };
                static constexpr Pair kPairs[] = {
                    // 코어 기능 구조체(VkPhysicalDeviceFeatures)
                    {                                 SPIRVCapability::Geometry,                            RHIDeviceFeature::ShaderGeometry},
                    {                             SPIRVCapability::Tessellation,                        RHIDeviceFeature::ShaderTessellation},
                    {                        SPIRVCapability::GeometryPointSize,                           RHIDeviceFeature::ShaderPointSize},
                    {                    SPIRVCapability::TessellationPointSize,                           RHIDeviceFeature::ShaderPointSize},
                    {                                  SPIRVCapability::Float64,                             RHIDeviceFeature::ShaderFloat64},
                    {                                    SPIRVCapability::Int64,                               RHIDeviceFeature::ShaderInt64},
                    {                                    SPIRVCapability::Int16,                               RHIDeviceFeature::ShaderInt16},
                    {                             SPIRVCapability::ClipDistance,                        RHIDeviceFeature::ShaderClipDistance},
                    {                             SPIRVCapability::CullDistance,                        RHIDeviceFeature::ShaderCullDistance},
                    {                        SPIRVCapability::SampleRateShading,                          RHIDeviceFeature::ShaderSampleRate},
                    {                           SPIRVCapability::ImageCubeArray,                      RHIDeviceFeature::ShaderImageCubeArray},
                    {                         SPIRVCapability::SampledCubeArray,                      RHIDeviceFeature::ShaderImageCubeArray},
                    {                      SPIRVCapability::ImageGatherExtended,                 RHIDeviceFeature::ShaderImageGatherExtended},
                    {                                   SPIRVCapability::MinLOD,                      RHIDeviceFeature::ShaderResourceMinLOD},
                    {                  SPIRVCapability::StorageImageMultisample,             RHIDeviceFeature::ShaderStorageImageMultisample},
                    {            SPIRVCapability::StorageImageReadWithoutFormat,            RHIDeviceFeature::ShaderStorageImageReadNoFormat},
                    {           SPIRVCapability::StorageImageWriteWithoutFormat,           RHIDeviceFeature::ShaderStorageImageWriteNoFormat},
                    {                            SPIRVCapability::MultiViewport,                       RHIDeviceFeature::ShaderMultiViewport},
                    // 1.1 · 1.2 기능 구조체
                    {                           SPIRVCapability::DrawParameters,                      RHIDeviceFeature::ShaderDrawParameters},
                    {                 SPIRVCapability::StorageBuffer16BitAccess,                  RHIDeviceFeature::StorageBuffer16BitAccess},
                    {       SPIRVCapability::UniformAndStorageBuffer16BitAccess,        RHIDeviceFeature::UniformAndStorageBuffer16BitAccess},
                    {                    SPIRVCapability::StoragePushConstant16,                     RHIDeviceFeature::StoragePushConstant16},
                    {                     SPIRVCapability::StorageInputOutput16,                      RHIDeviceFeature::StorageInputOutput16},
                    {                                SPIRVCapability::MultiView,                           RHIDeviceFeature::ShaderMultiview},
                    {            SPIRVCapability::VariablePointersStorageBuffer,             RHIDeviceFeature::VariablePointersStorageBuffer},
                    {                         SPIRVCapability::VariablePointers,                          RHIDeviceFeature::VariablePointers},
                    {                                  SPIRVCapability::Float16,                             RHIDeviceFeature::ShaderFloat16},
                    {                                     SPIRVCapability::Int8,                                RHIDeviceFeature::ShaderInt8},
                    {                  SPIRVCapability::StorageBuffer8BitAccess,                   RHIDeviceFeature::StorageBuffer8BitAccess},
                    {        SPIRVCapability::UniformAndStorageBuffer8BitAccess,         RHIDeviceFeature::UniformAndStorageBuffer8BitAccess},
                    {                     SPIRVCapability::StoragePushConstant8,                      RHIDeviceFeature::StoragePushConstant8},
                    {                             SPIRVCapability::Int64Atomics,                        RHIDeviceFeature::ShaderInt64Atomics},
                    {                              SPIRVCapability::ShaderLayer,                         RHIDeviceFeature::ShaderOutputLayer},
                    {                      SPIRVCapability::ShaderViewportIndex,                 RHIDeviceFeature::ShaderOutputViewportIndex},
                    {                   SPIRVCapability::RuntimeDescriptorArray,                    RHIDeviceFeature::RuntimeDescriptorArray},
                    {     SPIRVCapability::UniformBufferArrayNonUniformIndexing,      RHIDeviceFeature::UniformBufferArrayNonUniformIndexing},
                    {      SPIRVCapability::SampledImageArrayNonUniformIndexing,       RHIDeviceFeature::SampledImageArrayNonUniformIndexing},
                    {     SPIRVCapability::StorageBufferArrayNonUniformIndexing,      RHIDeviceFeature::StorageBufferArrayNonUniformIndexing},
                    {      SPIRVCapability::StorageImageArrayNonUniformIndexing,       RHIDeviceFeature::StorageImageArrayNonUniformIndexing},
                    {SPIRVCapability::UniformTexelBufferArrayNonUniformIndexing, RHIDeviceFeature::UniformTexelBufferArrayNonUniformIndexing},
                    {SPIRVCapability::StorageTexelBufferArrayNonUniformIndexing, RHIDeviceFeature::StorageTexelBufferArrayNonUniformIndexing},
                    {                        SPIRVCapability::VulkanMemoryModel,                         RHIDeviceFeature::VulkanMemoryModel},
                    {             SPIRVCapability::VulkanMemoryModelDeviceScope,                         RHIDeviceFeature::VulkanMemoryModel}, // 표 기능 하나가 두 비트를 함께 켠다
                    {           SPIRVCapability::PhysicalStorageBufferAddresses,                       RHIDeviceFeature::BufferDeviceAddress},
                };
                for ( const Pair& pair : kPairs )
                {
                    if ( pair._capability != capability )
                        continue;
                    outFeature = pair._feature;
                    return true;
                }
                return false;
            }

            /** @brief 헤더(5 워드) 뒤의 명령어를 모두 훑어 표를 채웁니다. 길이가 깨진 명령어에서 멈춥니다. */
            static void parseModule( const uint32* pWords, size_t wordCount, SPIRVModule& outModule )
            {
                size_t offset = 5;
                while ( offset < wordCount )
                {
                    const uint32 first = pWords[offset];
                    // SPIR-V 명령어 헤더: 상위 16비트 = WordCount, 하위 16비트 = Opcode (스펙 2.3 "Physical Layout").
                    const uint32  instructionWordCount = first >> 16;
                    const SPIRVOp opcode               = static_cast<SPIRVOp>( first & 0xFFFFu );
                    if ( instructionWordCount == 0 || offset + instructionWordCount > wordCount )
                        break;
                    if ( parseAnnotation( pWords + offset, instructionWordCount, opcode, outModule ) == false )
                        parseTypeOrValue( pWords + offset, instructionWordCount, opcode, outModule );
                    offset += instructionWordCount;
                }

                // ArrayStride 데코레이션은 타입 정의 앞에 온다. 지금 붙인다.
                for ( const auto& [typeID, stride] : outModule._mapArrayStride )
                {
                    auto it = outModule._mapType.find( typeID );
                    if ( it != outModule._mapType.end() )
                        it->second._arrayStride = stride;
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<ShaderReflectionData> ShaderReflectionUtil::reflectSPIRV( const vector<uint8>& bytecode )
    {
        using Internal = ShaderReflectionSPIRVInternal;
        if ( bytecode.size() < ShaderReflectionSPIRVInternal::kHeaderBytes || ( bytecode.size() % 4 ) != 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "SPIR-V bytecode size invalid" } );

        const uint32* pWords    = reinterpret_cast<const uint32*>( bytecode.data() );
        const size_t  wordCount = bytecode.size() / 4;
        if ( pWords[0] != ShaderReflectionUtil::kSPIRVMagic )
            return unexpected( Error{ ErrorKind::InvalidArgument, "not a SPIR-V module (bad magic)" } );

        Internal::SPIRVModule module;
        Internal::parseModule( pWords, wordCount, module );

        ShaderReflectionData data{};
        for ( const auto& [id, var] : module._mapVariable )
        {
            const auto bindingIt = module._mapBinding.find( id );
            if ( bindingIt == module._mapBinding.end() )
                continue; // 푸시 상수 · 입출력 변수. 바인딩 자리가 없다
            module.reflectBoundVariable( id, var, bindingIt->second, data );
        }
        if ( module._executionModel == SPIRVExecutionModel::Vertex )
            module.appendVertexInputs( data );
        data._groupSize         = module._groupSize;
        data._groupSharedBytes  = module.computeGroupSharedBytes();
        data._pushConstantBytes = module.computePushConstantBytes();

        SW_LOG_TRACE_ID( "ShaderReflection.ConstantBuffersBoundResourcesVertexInputs", "ConstantBuffers: %# BoundResources: %# VertexInputs: %#",
                         data._listConstantBuffer.size(), data._listResource.size(), data._listVertexInput.size() );
        return data;
    }

    RHIDeviceFeatureMask ShaderReflectionUtil::findSPIRVDeviceFeatures( const vector<uint8>& bytecode )
    {
        if ( bytecode.size() < ShaderReflectionSPIRVInternal::kHeaderBytes || ( bytecode.size() % 4 ) != 0 )
            return 0;
        const uint32* pWords    = reinterpret_cast<const uint32*>( bytecode.data() );
        const size_t  wordCount = bytecode.size() / 4;
        if ( pWords[0] != ShaderReflectionUtil::kSPIRVMagic )
            return 0;

        RHIDeviceFeatureMask          features = 0;
        bool                          bStores  = false;
        vector<SPIRVExecutionModel>   listExecutionModel;
        unordered_set<uint32>         uniqueBufferBlock;    ///< BufferBlock 장식이 붙은 구조체(SPIR-V 1.3 이하의 SSBO)
        unordered_map<uint32, uint32> mapUniformPointee;    ///< Uniform 저장 클래스 포인터 타입 → 가리키는 타입
        unordered_map<uint32, uint32> mapArrayElement;      ///< 배열 타입 → 원소 타입
        unordered_set<uint32>         uniqueStoragePointer; ///< 저장 자원(StorageBuffer · BufferBlock · 이미지 텍셀)을 가리키는 값 id
        const auto                    isStorage = [&uniqueStoragePointer]( uint32 id )
        { return uniqueStoragePointer.find( id ) != uniqueStoragePointer.end(); };

        size_t offset = 5;
        while ( offset < wordCount )
        {
            const uint32* const pInst = pWords + offset;
            const uint32        count = pInst[0] >> 16; // 명령어 첫 낱말: 상위 16 비트 = 낱말 수, 하위 16 비트 = 연산(명세 2.3 "Physical Layout")
            const SPIRVOp       op    = static_cast<SPIRVOp>( pInst[0] & 0xFFFFu );
            if ( count == 0 || offset + count > wordCount )
                break;
            offset += count;

            RHIDeviceFeature feature{};
            if ( op == SPIRVOp::Capability && count >= 2 && ShaderReflectionSPIRVInternal::findCapabilityFeature( static_cast<SPIRVCapability>( pInst[1] ), feature ) )
            {
                features |= RHIDeviceFeatureTable::makeBit( feature );
            }
            else if ( op == SPIRVOp::EntryPoint && count >= 3 )
            {
                listExecutionModel.push_back( static_cast<SPIRVExecutionModel>( pInst[1] ) );
            }
            else if ( op == SPIRVOp::Decorate && count >= 3 && static_cast<SPIRVDecoration>( pInst[2] ) == SPIRVDecoration::BufferBlock )
            {
                uniqueBufferBlock.insert( pInst[1] );
            }
            else if ( op == SPIRVOp::TypePointer && count >= 4 && static_cast<SPIRVStorageClass>( pInst[2] ) == SPIRVStorageClass::Uniform )
            {
                mapUniformPointee[pInst[1]] = pInst[3];
            }
            else if ( ( op == SPIRVOp::TypeArray && count >= 4 ) || ( op == SPIRVOp::TypeRuntimeArray && count >= 3 ) )
            {
                mapArrayElement[pInst[1]] = pInst[2];
            }
            else if ( op == SPIRVOp::Variable && count >= 4 )
            {
                // (결과 타입, 결과, 저장 클래스). Uniform 은 배열(bindless)을 벗긴 블록이 BufferBlock 이면 SSBO 다.
                const SPIRVStorageClass storageClass = static_cast<SPIRVStorageClass>( pInst[3] );
                bool                    bStorage     = storageClass == SPIRVStorageClass::StorageBuffer;
                if ( bStorage == false && storageClass == SPIRVStorageClass::Uniform )
                {
                    const auto pointeeIt = mapUniformPointee.find( pInst[1] );
                    uint32     typeID    = pointeeIt != mapUniformPointee.end() ? pointeeIt->second : 0u;
                    for ( auto arrayIt = mapArrayElement.find( typeID ); arrayIt != mapArrayElement.end(); arrayIt = mapArrayElement.find( typeID ) )
                    {
                        typeID = arrayIt->second;
                    }
                    bStorage = uniqueBufferBlock.find( typeID ) != uniqueBufferBlock.end();
                }
                if ( bStorage )
                    uniqueStoragePointer.insert( pInst[2] );
            }
            else if ( ( op == SPIRVOp::AccessChain || op == SPIRVOp::InBoundsAccessChain || op == SPIRVOp::PtrAccessChain || op == SPIRVOp::CopyObject ) && count >= 4 )
            {
                if ( isStorage( pInst[3] ) ) // (결과 타입, 결과, 바탕, …) — 저장 자원 안을 가리키는 포인터도 저장 자원이다
                    uniqueStoragePointer.insert( pInst[2] );
            }
            else if ( op == SPIRVOp::ImageTexelPointer && count >= 3 )
            {
                uniqueStoragePointer.insert( pInst[2] ); // 스토리지 이미지 텍셀 — 원자 연산만 받는다
            }
            else if ( op == SPIRVOp::ImageWrite )
            {
                bStores = true;
            }
            else if ( ( op == SPIRVOp::Store || op == SPIRVOp::AtomicStore || op == SPIRVOp::AtomicFlagClear ) && count >= 2 )
            {
                bStores = bStores || isStorage( pInst[1] ); // (포인터, …)
            }
            else
            {
                const bool bAtomic = op == SPIRVOp::AtomicLoad || ( SPIRVOp::AtomicExchange <= op && op <= SPIRVOp::AtomicXor ) || op == SPIRVOp::AtomicFlagTestAndSet ||
                                     op == SPIRVOp::AtomicFMinEXT || op == SPIRVOp::AtomicFMaxEXT || op == SPIRVOp::AtomicFAddEXT;
                if ( bAtomic && count >= 4 )
                    bStores = bStores || isStorage( pInst[3] ); // (결과 타입, 결과, 포인터, …)
            }
        }

        if ( bStores )
        {
            for ( const SPIRVExecutionModel model : listExecutionModel )
            {
                if ( model <= SPIRVExecutionModel::Geometry ) // 정점(0) · 테셀레이션 제어(1) · 평가(2) · 지오메트리(3)
                    features |= RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::VertexPipelineStores );
                else if ( model == SPIRVExecutionModel::Fragment )
                    features |= RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::FragmentStores );
            }
        }
        return features;
    }

} // namespace sw

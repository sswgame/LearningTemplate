#include "pch.h"

#include "Dev/Engine/Rendering/Graphics/RHI/BindlessIndexValidationLayer.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /**
         * @brief Debug 는 늘 죽은 번호를 검사하고, Release 는 성능 측정에 쓰는 빌드라 끈다(필요할 때 켠다). 선언을 하나로 두어 도구(launch-args)가 한 변수로 읽는다.
         * @details 자동화 체인(ctest `Scenario.*`)은 구성과 무관하게 `-gv_validateBindlessIndex=DeadIndex` 로 켠다(Test/Integration/Scenario/CMakeLists.txt — 부하 측정은 빼고).
         */
        constexpr BindlessIndexCheck kDefaultBindlessIndexCheck = build::kDebug ? BindlessIndexCheck::DeadIndex : BindlessIndexCheck::Off;

        /**
         * @brief 보고한 위치의 키입니다 — 패스 · 필드 이름의 비교 인덱스(`hashed_string` 이 같은 이름을 가리는 값)와 원소 번호를 그대로 둡니다.
         * @details 해시 하나로 접으면 서로 다른 위치가 충돌했을 때 두 번째 위치의 오류가 조용히 사라진다. 해시는 버킷만 고르고 같은 위치인지는 세 값이 가린다.
         */
        struct BindlessSiteKey
        {
            uint32 _passIndex{ 0 };
            uint32 _fieldIndex{ 0 };
            uint32 _element{ 0 };

            [[nodiscard]] uint64 computeHash() const { return Hash::compute<HashAlgorithm::Local>( _passIndex, _fieldIndex, _element ); }
            [[nodiscard]] bool   operator==( const BindlessSiteKey& other ) const { return _passIndex == other._passIndex && _fieldIndex == other._fieldIndex && _element == other._element; }
        };

        /** @brief 원소 크기 표의 키입니다. 번호는 장치마다 다르다. */
        struct BindlessViewKey
        {
            const IRHIDevice* _pDevice{ nullptr };
            RHIBufferSRVIndex _buffer;

            [[nodiscard]] uint64 computeHash() const { return Hash::compute<HashAlgorithm::Local>( reinterpret_cast<uint64>( _pDevice ), _buffer.getValue() ); }
            [[nodiscard]] bool   operator==( const BindlessViewKey& other ) const { return _pDevice == other._pDevice && _buffer == other._buffer; }
        };

        struct BindlessIndexValidationLayerInternal
        {
            static BindlessSiteKey makeSiteKey( const hashed_string& passName, const hashed_string& fieldName, uint32 element )
            {
                return BindlessSiteKey{ passName.getIndex(), fieldName.getIndex(), element };
            }
            static const utf8* getPassLabel( const hashed_string& passName ) { return passName.empty() ? "<no pass>" : passName.c_str(); }
            static const utf8* getFieldLabel( const hashed_string& fieldName ) { return fieldName.empty() ? "<unnamed>" : fieldName.c_str(); }
        };
    } // namespace

    /**
     * @brief `-gv_validateBindlessIndex=<수준>`: 셰이더에 넘기기 직전의 bindless 인덱스 검사(Graphics README "함정과 주의").
     * @details Debug 는 늘 죽은 번호를 검사한다. Release 는 성능 측정에 쓰는 빌드라(검사는 드로우마다 읽기 잠금 하나) 끄고 필요할 때 켠다 — 자동화 체인은 인자로 켠다.
     *          TraceAbsent 는 "없음" 번호가 셰이더로 가는 자리도 남긴다 — 드라이버가 디스크립터 읽기를 분기 앞으로 끌어올려 디바이스를 잃었을 때 후보를 고른다.
     */
    SW_TEST_GLOBAL_VARIABLE( BindlessIndexCheck, gv_validateBindlessIndex, kDefaultBindlessIndexCheck,
                             "셰이더에 넘기는 bindless 인덱스 검사 (Off / DeadIndex=죽은 번호, Debug 기본 / TraceAbsent='없음' 번호가 가는 자리까지)" );

    struct BindlessIndexValidationLayer::State
    {
        mutable mutex                                      _mutex;
        unordered_set<BindlessSiteKey> _uniqueReportedSite SW_GUARDED_BY( _mutex );
        unordered_set<BindlessSiteKey> _uniqueAbsentSite   SW_GUARDED_BY( _mutex );
        unordered_set<BindlessSiteKey> _uniqueStrideSite   SW_GUARDED_BY( _mutex );

        mutable spin_lock                                 _strideMutex;
        unordered_map<BindlessViewKey, uint32> _mapStride SW_GUARDED_BY( _strideMutex ); ///< 구조 버퍼 SRV → 원소 바이트 수
    };

    BindlessIndexValidationLayer::BindlessIndexValidationLayer()
        : _pState{ make_unique<State>() }
    {
    }

    BindlessIndexValidationLayer::~BindlessIndexValidationLayer() = default;

    void BindlessIndexValidationLayer::onStructuredViewCreated( const IRHIDevice& device, RHIBufferSRVIndex buffer, uint32 elementSize )
    {
        scoped_lock<spin_lock> lock{ _pState->_strideMutex };
        _pState->_mapStride[BindlessViewKey{ &device, buffer }] = elementSize;
    }

    void BindlessIndexValidationLayer::onStructuredViewReleased( const IRHIDevice& device, RHIBufferSRVIndex buffer )
    {
        scoped_lock<spin_lock> lock{ _pState->_strideMutex };
        _pState->_mapStride.erase( BindlessViewKey{ &device, buffer } );
    }

    void BindlessIndexValidationLayer::onShaderTextureIndex( const IRHIDevice& device, RHITextureSRVIndex index, const hashed_string& passName, const hashed_string& fieldName, uint32 element )
    {
        reportIndex( device, RHIViewableType::Texture, index, passName, fieldName, element );
    }

    void BindlessIndexValidationLayer::onShaderBufferIndex( const IRHIDevice& device, RHIBufferSRVIndex index, const hashed_string& passName, const hashed_string& fieldName, uint32 element )
    {
        reportIndex( device, RHIViewableType::Buffer, index, passName, fieldName, element );
    }

    void BindlessIndexValidationLayer::reportIndex( const IRHIDevice& device, RHIViewableType space, RHIDescriptorIndex index, const hashed_string& passName, const hashed_string& fieldName,
                                                    uint32 element )
    {
        using Internal = BindlessIndexValidationLayerInternal;
        if ( isActive() == false )
            return;
        const BindlessIndexCheck level = gv_validateBindlessIndex;
        if ( level < BindlessIndexCheck::DeadIndex )
            return;
        const bool bAbsent = index == kInvalidDescriptorIndex;
        if ( bAbsent && level < BindlessIndexCheck::TraceAbsent )
            return;
        if ( bAbsent == false && device.isBindlessIndexLive( space, index ) )
            return;
        bool bFirst = false;
        {
            scoped_lock<mutex> lock{ _pState->_mutex };
            auto&              uniqueSite = bAbsent ? _pState->_uniqueAbsentSite : _pState->_uniqueReportedSite;
            bFirst                        = uniqueSite.insert( Internal::makeSiteKey( passName, fieldName, element ) ).second;
        }
        if ( bFirst == false )
            return;
        if ( bAbsent )
        {
            SW_LOG_INFO_ID( "BindlessIndexValidator.PassFieldAbsentKInvalidDescriptorIndex",
                            "[BindlessIndex] pass '%#' field '%#'[%#] = absent (kInvalidDescriptorIndex) — the shader must not form a descriptor address from it", Internal::getPassLabel( passName ),
                            Internal::getFieldLabel( fieldName ), element );
            return;
        }
        SW_LOG_ERROR_ID( "RHI.BindlessIndexDead", "[BindlessIndex] pass '%#' field '%#'[%#] = %# is not a live %# slot — the shader would read a freed or never-written descriptor",
                         Internal::getPassLabel( passName ), Internal::getFieldLabel( fieldName ), element, index.getValue(), EnumNameCache::getEnumName( space ) );
    }

    void BindlessIndexValidationLayer::onShaderElementSize( const IRHIDevice& device, RHIBufferSRVIndex buffer, uint32 shaderElementSize, const hashed_string& passName,
                                                            const hashed_string& fieldName )
    {
        using Internal                      = BindlessIndexValidationLayerInternal;
        const BindlessIndexCheck level      = gv_validateBindlessIndex;
        const bool               bReporting = isActive() && level >= BindlessIndexCheck::DeadIndex;
        if ( bReporting == false || shaderElementSize == 0 )
            return;
        uint32 bufferElementSize = 0;
        {
            shared_lock<spin_lock> lock{ _pState->_strideMutex };
            const auto             it = _pState->_mapStride.find( BindlessViewKey{ &device, buffer } );
            bufferElementSize         = it != _pState->_mapStride.end() ? it->second : 0u;
        }
        if ( bufferElementSize == 0 || shaderElementSize == bufferElementSize )
            return;
        bool bFirst = false;
        {
            scoped_lock<mutex> lock{ _pState->_mutex };
            bFirst = _pState->_uniqueStrideSite.insert( Internal::makeSiteKey( passName, fieldName, 0 ) ).second;
        }
        if ( bFirst )
        {
            SW_LOG_ERROR_ID( "RHI.StructuredStrideMismatch", "[BindlessIndex] pass '%#' buffer '%#' was created with %#-byte elements but the shader declares %#-byte elements — element reads are misaligned",
                             Internal::getPassLabel( passName ), Internal::getFieldLabel( fieldName ), bufferElementSize, shaderElementSize );
        }
    }

    uint32 BindlessIndexValidationLayer::getReportCount() const
    {
        scoped_lock<mutex> lock{ _pState->_mutex };
        return static_cast<uint32>( _pState->_uniqueReportedSite.size() );
    }

    uint32 BindlessIndexValidationLayer::getAbsentNoteCount() const
    {
        scoped_lock<mutex> lock{ _pState->_mutex };
        return static_cast<uint32>( _pState->_uniqueAbsentSite.size() );
    }

    uint32 BindlessIndexValidationLayer::getStrideReportCount() const
    {
        scoped_lock<mutex> lock{ _pState->_mutex };
        return static_cast<uint32>( _pState->_uniqueStrideSite.size() );
    }

    namespace
    {
        /** @brief 창구에 건 객체와 그 구독입니다. 첫 구조 버퍼보다 앞서야 해 모듈이 올라올 때(main 전) 걸고, 모듈이 내려가면 비웁니다. */
        struct BoundBindlessIndexValidationLayer
        {
            BindlessIndexValidationLayer            _layer;
            IShaderResourceSink::Slot::Subscription _subscription{ IShaderResourceSink::getSlot().bind( &_layer ) };
        };
        BoundBindlessIndexValidationLayer s_boundLayer;
    } // namespace

    BindlessIndexValidationLayer& BindlessIndexValidationLayer::get()
    {
        return s_boundLayer._layer;
    }
} // namespace sw

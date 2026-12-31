/**
 * @file LiveLinkFaceLayout.h
 * @brief Live Link Face(iOS · ARKit 얼굴 추적) UDP 패킷을 읽어 얼굴 리그의 표정 채널로 내는 쪽입니다 — 패킷 배치 표 · 리그별 채널 연결 표 · 패킷 해석 · 실시간 입력.
 * @details 패킷은 언리얼 `FArchive` 직렬화를 빅 엔디언으로 쓴 것이다: 판 번호(uint8) · 장치 id(FString) · 주체 이름(FString) · 프레임 시각(int32 프레임,
 *          float 서브프레임, int32 분자, int32 분모) · 채널 수(uint8) · 채널 값(float × 수). FString 은 int32 길이(끝 널 포함) 뒤 ANSI 바이트다.
 *          채널의 순서와 판 번호는 데이터(배치 표, 엔진 기본 `engine/animation/live_link_face.xml`, 연결 표가 고른다)가 기준이다. 앱 판이 바뀌면 데이터를 고친다.
 *          다른 판의 패킷은 오류다.
 *          실제 장치로는 확인하지 않았다(합성 패킷 테스트만). 언리얼 Live Link Face · ARKit `ARFaceAnchor.blendShapes` 에 해당한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    /**
     * @struct LiveLinkFaceLayout
     * @brief 패킷의 판 번호와 채널 순서입니다(데이터, 엔진 기본은 `engine/animation/live_link_face.xml` — 연결 표의 `_layoutPath` 가 가리킨다).
     */
    REFLECT()
    struct SW_API LiveLinkFaceLayout : public ReflectedXMLAsset<LiveLinkFaceLayout>
    {
        REFLECT_BODY();

        /** @brief 이 데이터 종류입니다(표에 올리지 않는다 — 카탈로그 편집기의 표가 아니다). 접미사가 없어 타입 있는 참조는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeDataFile( "LiveLinkFaceLayout", AssetTypeDesc::PathRule{ {}, {}, "/live_link_face.xml" }, {} );

        PROPERTY( Min = 0, Max = 255, Tooltip = "Packet version byte this layout reads (other versions are rejected)" )
        int32 _packetVersion{ 0 };
        PROPERTY( Tooltip = "Channel names in packet order (ARKit blend shapes, then head and eye rotations)" )
        vector<hashed_string> _listChannel;

        /** @brief 채널이 있고, 이름이 비지 않고 겹치지 않는지 봅니다. 어긋나면 @p context 에 오류를 적습니다. */
        void validate( ValidationContext& context ) const;
    };

    /** @struct LiveLinkFaceChannelWeight @brief 표정 하나에 더하는 패킷 채널 하나와 그 배율입니다. */
    REFLECT()
    struct SW_API LiveLinkFaceChannelWeight
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Packet channel name (LiveLinkFaceLayout::_listChannel)" )
        hashed_string _channel;
        PROPERTY( Tooltip = "Scale of the channel value added to the expression" )
        float32 _scale{ 1.0f };
    };

    /** @struct LiveLinkFaceExpression @brief 얼굴 리그 표정 하나와, 그 값을 이루는 패킷 채널들입니다(값 = 채널 × 배율의 합). */
    REFLECT()
    struct SW_API LiveLinkFaceExpression
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Facial rig expression name the channels drive" )
        hashed_string _expression;
        PROPERTY( Tooltip = "Channels summed (value x scale) into the expression" )
        vector<LiveLinkFaceChannelWeight> _listChannel;
    };

    /**
     * @struct LiveLinkFaceMapping
     * @brief 패킷 채널에서 얼굴 리그 표정으로 가는 연결 표입니다(머리마다 하나, `<머리>.livelinkface.xml`). 읽을 패킷 배치 표(`_layoutPath`)를 데이터가 고릅니다.
     */
    REFLECT()
    struct SW_API LiveLinkFaceMapping : public ReflectedXMLAsset<LiveLinkFaceMapping>
    {
        REFLECT_BODY();

        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".livelinkface.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `LiveLinkFaceLayout.cpp` 의 `SW_SHARED_ASSET_CACHE`). */
        static constexpr AssetTypeDesc kAssetType{ "LiveLinkFaceMapping", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        PROPERTY( Tooltip = "Packet layout this mapping reads (LiveLinkFaceLayout, e.g. engine/animation/live_link_face.xml) - required" )
        AssetRef<LiveLinkFaceLayout> _layoutPath;
        PROPERTY( Tooltip = "Expressions and the packet channels that drive them" )
        vector<LiveLinkFaceExpression> _listExpression;

        /**
         * @brief 읽은 뒤 단계입니다(`ReflectedXMLFile::finishAsset`). 적은 배치 표(`_layoutPath`)를 읽어 쥐고 표정을 대조합니다(배치 표 없음 · 모르는 채널 · 빈 표정 · 겹친 표정은 오류).
         * @details 언리얼 `PostLoad` 가 의존 에셋을 읽어 쥐는 자리다. 배치 표를 바깥 인자로 받지 않고 연결 표가 쥐므로 읽기 몸통이 `ReflectedXMLAsset` 하나다.
         */
        [[nodiscard]] bool postLoad( string_view sourceLabel );
        /** @brief 읽을 때 `_layoutPath` 에서 읽은 패킷 배치 표입니다. 읽기 전이나 실패하면 빈 표입니다. */
        const LiveLinkFaceLayout& getLayout() const { return _layout; }

    private:
        LiveLinkFaceLayout _layout; ///< `postLoad` 가 채운다(칸이 아니다)
    };

    /** @brief 연결 표를 경로마다 한 벌 나눠 줍니다("LiveLinkFaceMapping", 인스턴스화는 `LiveLinkFaceLayout.cpp`). 씬 미리 읽기가 배치 표까지 함께 붙든다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, LiveLinkFaceMapping );

    /** @struct LiveLinkFaceFrame @brief 패킷 하나를 푼 값입니다. */
    struct SW_API LiveLinkFaceFrame
    {
        string          _deviceID;
        string          _subjectName;
        int32           _frameNumber{ 0 };
        vector<float32> _listValue; ///< 배치 표의 채널 순서

        // 패킷 해석입니다(파일 머리말의 형식).
        /**
         * @brief @p pData(@p size 바이트)를 @p layout 대로 푼 프레임입니다. 판 번호 · 채널 수가 다르거나 길이가 모자라거나 남으면 그 까닭(`InvalidArgument`)입니다.
         */
        [[nodiscard]] static expected<LiveLinkFaceFrame> parse( const uint8* pData, size_t size, const LiveLinkFaceLayout& layout );
        /** @brief @p frame 을 같은 형식으로 씁니다(테스트 · 송신 흉내). 채널 수는 @p frame 의 값 수입니다. */
        static void write( const LiveLinkFaceFrame& frame, uint8 version, vector<uint8>& outBytes );
    };

    /**
     * @class LiveLinkFaceSource
     * @brief 푼 패킷을 표정 채널로 내는 실시간 입력입니다(`FacialAnimationComponent::registerLiveSource`). 받은 패킷이 없으면 어떤 채널도 내지 않습니다.
     * @details 게임 스레드에서 프레임마다 읽는다(얼굴 단계 앞, `prepareAnimationFrame`). 채널 이름은 얼굴 리그의 표정 이름이다(애니메이터의 표정 커브와 같은 자리, 값이 더해진다).
     *          실시간 얼굴 입력은 이 형식 하나다 — 다른 장치(ARKit 블렌드셰이프 등)가 생기면 그때 창구 인터페이스를 둔다.
     */
    class SW_API LiveLinkFaceSource
    {
    public:
        LiveLinkFaceSource();

        /** @brief 연결 표를 채널 번호로 풀어 둡니다(표는 이미 배치 표와 대조됐다). */
        void initialize( const LiveLinkFaceLayout& layout, const LiveLinkFaceMapping& mapping );
        /** @brief 받은 프레임을 표정 값으로 옮깁니다. 값 수가 배치 표와 다르면(풀기가 이미 거른다) 무시합니다. */
        void applyFrame( const LiveLinkFaceFrame& frame );
        /** @brief 받은 프레임을 버립니다(패킷이 끊김). 다음 `applyFrame` 까지 어떤 채널도 내지 않습니다. */
        void clearFrame() { _bHasFrame = SW_FALSE; }
        /** @brief 받은 프레임이 있는지입니다. */
        bool hasFrame() const { return _bHasFrame; }

        /** @brief 표정 @p expression 의 입력 번호입니다. 이 입력이 내지 않는 표정이면 비어 있습니다(해시 조회 — 번호는 `getGeneration` 이 같은 동안 유효하다). */
        [[nodiscard]] optional<uint32> findInputIndex( const hashed_string& expression ) const;
        /** @brief 입력 @p index(`findInputIndex`)의 지금 값(보통 0..1)입니다. 받은 프레임이 없으면(`hasFrame`) 0 입니다. */
        float32 getInputValue( uint32 index ) const { return _listExpression[index]._value; }
        /** @brief `initialize` 를 다시 부를 때마다 오르는 번호입니다. 입력 번호를 캐시한 쪽이 견줘 다시 짓는다. */
        uint32 getGeneration() const { return _generation; }

    private:
        struct ExpressionInput
        {
            hashed_string   _expression{};
            vector<uint32>  _listChannelIndex{};
            vector<float32> _listScale{};
            float32         _value{ 0.0f };
        };

        vector<ExpressionInput>              _listExpression;
        unordered_map<hashed_string, uint32> _mapExpressionIndex; ///< 표정 이름 → `_listExpression` 번호
        uint32                               _channelCount;
        uint32                               _generation;
        uint8                                _bHasFrame : 1;
    };
} // namespace sw

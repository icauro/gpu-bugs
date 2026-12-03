[[vk::constant_id(0)]] const bool kSpec = false;

struct Push {
    uint64_t input;
    uint64_t output;
};

[[vk::push_constant]] Push push;

[numthreads(64, 1, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID) {
    uint kind = vk::RawBufferLoad<uint>(push.input + uint64_t(tid.x) * 4, 4);
    if (kSpec && (kind == 3u || kind == 9u)) {
        return;
    }
    bool special = (kind == 3u || kind == 9u);
    vk::RawBufferStore<float>(push.output + uint64_t(tid.x) * 4, special ? 999.0 : 42.0, 4);
}

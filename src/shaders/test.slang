struct PushConstants {
    float4* positions;
    uint    count;
    float   dt;
};

[[vk::push_constant]] PushConstants pc;

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint i = tid.x;
    if (i >= pc.count) {
        return;
    }
    pc.positions[i].y -= 9.81 * pc.dt;
}

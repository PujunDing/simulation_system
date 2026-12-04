# 场景配置

[第 4.3 节八种点云网络环境](vobree/environments/README.md) 沿用 62101 号配对种子的原始容量及双向传播轨迹。用于观察同向背景竞争和分级调度代价时，另选 [点云竞争场景](network/vobree-competition.json) 或 [双目竞争场景](network/webrtc-competition.json)。

经核实的网络工况、配对实验清单和原型端侧参数放在这里。每次运行按 [scenario 契约](../contracts/v1/scenario.schema.json) 固化一份输入，记录素材与端侧配置的散列、随机种子、观测窗、随访期和有向瓶颈。第一份正式配置应与三跳校准用例 T01 一起提交。格式样例见 [contracts/examples](../contracts/examples/)。

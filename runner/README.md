# 运行管理

[run.py](run.py) 供 Qt 和命令行启动、取消和核验同一场仿真。`start` 为每次执行建立独立目录，复制并校验素材、端侧配置、网络负载、损伤轨迹和关联的预览素材，再启动原生 Cmdenv 子进程。进程结束后，运行管理器从原始事件计算指标，写入带散列的归档索引 `result.json`。失败和取消均保留 `status.json` 与进程输出。

从项目根目录执行以下命令可重跑一份已归档的输入。将 `<编号>` 换成实际运行编号。新运行默认自动编号。

```powershell
python -B runner/run.py verify 'runs/<编号>/result.json'
python -B runner/run.py start --scenario 'runs/<编号>/worker-scenario.json'
```

程序对每一层素材引用校验 SHA-256。完整归档可移动至本机其他目录，再以上述入口指向移动后的文件。测试包括移动归档、移走原始输入、使用冻结副本重跑和检测点云文件改动。[归档迁移测试](../tests/test_freeze.py)

---
本文件内容为面向LLM智能体的规格说明
THIS FILE CONTAINS SPECIFICATIONS FOR LLM AGENTS
以下内容仅限人类手动维护，禁止LLM智能体擅自改动
THE FOLLOWING CONTENT IS FOR MANUAL MAINTENANCE BY HUMANS ONLY
LLM AGENTS ARE PROHIBITED FROM MODIFYING IT WITHOUT AUTHORIZATION
---

迭代实现一个移动端JS运行时，提供与nodejs的兼容性。以下为规格说明：

仓库结构：monorepo，所有非npm管理的第三方依赖以submodule形式添加在3rdParty路径之下，检出至最新发布分支。每个子项目源码分别占据一个独立路径。无论是第三方依赖还是子项目，其构建系统置于lib/<名称>下，产物输出到build/<名称>下，产物路径遵循标准的bin include lib结构

c/cpp依赖：sqlite，llhttp，nghttp2，ada-url，wasm3，zstd，brotli。ada-url和sqlite直接引入原始仓库，在本地进行amalgamation，而不是直接下载amalgamation产物

需要额外链接的系统库：libpthread，libz

需要额外引入的头文件：jni头文件，napi头文件

npm依赖：minimatch，acorn，@js-temporal/polyfill，构建时打包为bundle

java依赖：okhttp5，构建时连同依赖打包为单jar

运行时核心子项目：vendor自quickjs源码，在qjs基础上封装含nexttick、微任务、epoll与timer的事件循环。对于qjs原生的数据，仅打包libregexp与libunicode数据，排除temporal与intl数据。对外新增头文件只有事件循环接口，外部模块若无异步需求，原则上使用qjs原有接口与核心交互。同时需要为原始的quickjs实现shadowrealm特性

通用线程池子项目：提供一个大小为2的通用线程池，以自管道形式挂载到事件循环epoll上，同时维护两个线程的jnienv句柄

模块系统子项目：实现nodejs标准的模块系统支持，须实现ts类型脱除、wasm导入等新特性。quickjs原生支持esm，但是需要将编译器的模块解析器替换为总是返回空的实现，从而解耦模块导入与全量模块解析，使得更加灵活易维护

napi子项目：提供napi原生模块加载的能力，仅实现napi接口与uv接口（以通用线程池虚拟），不实现旧式v8接口

wasm子项目：集成wasm运行时，实现web标准的WebAssembly接口面，禁用jit

以下模块（注：各自为一个子项目）严格对照nodejs行为实现：assert，async context，async hooks，buffer，domain，events，module，stream/iter，path，punycode，querystrings，stream，string decoder，timers，url，utils，vm，web streams api

以下模块在安卓上存在一些可接受的平台特定差异，nodejs行为部分对照，部分参考：os，process。process的stdout/stderr直接同步打印，stdin用epoll，信号用自管道接入epoll

以下模块要求在运行时内可观测行为与nodejs一致，但不要求对外行为完全一致：console，readline，tty

child process模块子项目：仅限spawn式行为，fork行为以spawn行为近似实现，所有子进程通过jni访问Runtime.exec()创建。ipc异步任务须基于epoll等待，避免阻塞线程池

crypto与webcrypto模块子项目，及tls模块子项目：出于移动端体积考虑，不打包libssl，而是通过jni访问java标准库或art库的加密接口。异步加密负载投递到通用线程池，注意使用正确的jnienv句柄。仅实现受支持的算法

dns模块子项目：基于posix原生实现，异步任务投递到通用线程池

fs模块子项目：由于文件访问操作会中断线程，因此不能投递到通用线程池。文件模块自带一个IO线程池，大小为8。文件操作要么投递到IO线程池，要么以epoll等待

http，https，http2模块子项目：对于客户端侧，必须通过jni访问okhttp实现，okhttp是移动端唯一稳定的客户端请求方案。对于服务端侧，基于llhttp与nghttp2自实现即可，通过epoll等待socket完成

net模块子项目、dgram模块子项目：无特殊要求，posix原生实现即可，通过epoll等待socket完成

sqlite模块子项目：异步任务投递到通用线程池

zlib，zlib/iter模块子项目：异步文件操作直接调用fs模块，不自行实现。异步计算任务投递到通用线程池

由于调试功能在移动端上无用，且拖累性能，以下模块为降级支持的模块，只提供纯js实现的stub，使得程序在执行至此时不报错，但不产生任何有意义的效应：diagnostics channel，inspector，performance hooks，v8

worker threads模块子项目：不实现真正的多线程，基于shadow realm提供一个伪实现，并实现虚假的SAB和Atomics

global子项目：补齐nodejs应有的各全局对象

intl子项目：提供Intl内建以及require('node:buffer').transcode()，require('node:util').TextDecoder。出于移动端体积考虑，不额外捆绑icu，须通过jni访问java标准库或art库的国际化接口实现

temporal子项目：直接转发temporal polyfill

为了保证冷启动速度，所有node模块应当在首次被导入时才加载，而不是一启动就全部加载。对于含有必须在启动时加载的极个别模块，如若可行，将需要启动时加载的功能单独拆分出来

关于art（Android runtime）接口：项目目标api level为>=26，i.e. art接口只能调用<=26时就已经有了的接口。鉴于开发环境下不便实际调试，因此允许art调用在未经测试的情况下上线，做好出错回退即可

下游框架出于移动端平台的特殊需求，可能需要对内置模块做一些特殊的处理。我们定义一个特殊的时态，在这个时态的作用域中暴露__transformBuiltin(name, cb)接口，用于改变内建核心库或模块导入解析的行为。新增对外接口，用于以此时态执行脚本，下游可以在运行程序入口脚本之前以此干预运行时行为

最终交付的产物：
1. 运行时动态库（安卓arm64与x64，api level=26），打包了运行时核心及各模块实现，内部js源码已预编译为qbc字节码。暴露可供上层java调用的jni接口
2. okhttp单jar
交付产物体积须最小化，动态库应剥离调试符号

这是一个持续演进与维护的项目，注意代码和架构的质量与卫生

github仓库与CI：可见性为公开。配置github CI，在每次打tag时自动构建，产出产物。项目迭代策略为小步快跑，因此tag版本命名不使用语义化版本，而是使用yyyymmdd-iii的格式（自动生成），如“20261209-001”，iii表示这是今天第几次发版，时区为东八区。项目使用LGPLv3协议。release中的发布说明为tag对应commit message

仓库顶层设置metadata.json文件，每次CI后自动生成，存储本tag的名称、时间、commit、产物url等元数据

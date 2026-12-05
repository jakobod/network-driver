# network-driver
A network abstraction framework aimed at implementing different (multithreaded) multiplexing solutions, encapsulated by a common API.
This is a project I work on in my free time. It may be useful to some, but I just have fun designing this framework :)

# Requirements

- C++26 (tested with GCC 16, Clang 23 and Apple Clang 21)
- Linux >= 2.6.2 (Epoll introduced EPOLLONESHOT with this version)
- CMake >= 3.25
- Threads

# How to
building the project is accomplished by doing
```
# See ./configure --help for all options
./configure
make -C build -j$(nproc)
```

If one wants to build tests, they have to be enabled explicitly
```
./configure --enable-testing
make -C build -j$(nproc)
make -C build test
```

The development container has all compilers and libraries, and allows io_uring
```
docker compose run --rm dev
cmake --preset default -B build/linux   # or: --preset clang
cmake --build build/linux
build/linux/lib_net_test
```

There are many tests bundled with this project, but they may not provide a good base to start. Have a look at my [benchmark](https://github.com/jakobod/network-driver-benchmark) repo where I actually put the whole stack to some use. 


# Features
- Multithreaded epoll implementation (kqueue on macOS)
- io_uring implementation (Linux only, enabled with `./configure --enable-uring`)
- Stream and datagram transports
- Logging, configurable with `./configure --log-level=LEVEL`

# TODO
- [ ] Check for race-conditions?!
- [ ] EBPF?! - https://www.nginx.com/blog/our-roadmap-quic-http-3-support-nginx/

# Interesting Links
- https://idea.popcount.org/2017-02-20-epoll-is-fundamentally-broken-12/
- https://idea.popcount.org/2017-03-20-epoll-is-fundamentally-broken-22/

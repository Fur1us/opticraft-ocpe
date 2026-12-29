#include "java/JavaNetwork.h"

#ifdef PSP_PLATFORM

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include <pspnet.h>
#include <pspnet_apctl.h>
#include <pspnet_inet.h>
#include <pspnet_resolver.h>
#include <pspthreadman.h>
#include <psputility.h>
#include <psputility_netmodules.h>
#include <psputility_netconf.h>
#include <psputility_sysparam.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include "platform/RenderAPI.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <istream>
#include <ostream>
#include <streambuf>
#include <string>
#include <vector>

namespace
{
bool s_netModulesReady = false;
bool s_netReady = false;
bool s_netFailed = false;
std::string s_lastNetError;

void recordNetError(const char *stage, int code)
{
    char buf[96];
    std::snprintf(buf, sizeof(buf), "Wi-Fi [%s]: 0x%08X", stage, static_cast<unsigned int>(code));
    s_lastNetError = buf;
    FILE *f = std::fopen("wifi_diag.txt", "a");
    if (f)
    {
        std::fprintf(f, "%s\n", buf);
        std::fclose(f);
    }
}

bool ensurePspNetModules()
{
    if (s_netModulesReady)
        return true;

    s_lastNetError.clear();
    const int modCommon = sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON);
    if (modCommon < 0 &&
        modCommon != static_cast<int>(0x80110802) &&
        modCommon != static_cast<int>(0x80111101))
    {
        recordNetError("modCommon", modCommon);
        return false;
    }
    const int modInet = sceUtilityLoadNetModule(PSP_NET_MODULE_INET);
    if (modInet < 0 &&
        modInet != static_cast<int>(0x80110802) &&
        modInet != static_cast<int>(0x80111101))
    {
        recordNetError("modInet", modInet);
        return false;
    }

    int ret = sceNetInit(128 * 1024, 42, 4 * 1024, 42, 4 * 1024);
    if (ret < 0 && ret != static_cast<int>(0x80410101))
    {
        recordNetError("sceNetInit", ret);
        return false;
    }
    ret = sceNetInetInit();
    if (ret < 0 && ret != static_cast<int>(0x80410201))
    {
        recordNetError("sceNetInetInit", ret);
        return false;
    }
    ret = sceNetResolverInit();
    if (ret < 0 && ret != static_cast<int>(0x80410401))
    {
        recordNetError("sceNetResolverInit", ret);
        return false;
    }
    ret = sceNetApctlInit(0x8000, 48);
    if (ret < 0 && ret != static_cast<int>(0x80410a01))
    {
        recordNetError("sceNetApctlInit", ret);
        return false;
    }

    s_netFailed = false;
    s_netModulesReady = true;
    return true;
}

bool ensurePspNetwork()
{
    if (!ensurePspNetModules())
        return false;

    int state = 0;
    if (sceNetApctlGetState(&state) < 0)
        return false;

    if (state == PSP_NET_APCTL_STATE_GOT_IP)
    {
        s_netReady = true;
        return true;
    }

    if (sceNetApctlConnect(1) < 0)
        return false;

    // Bounded 8-second wait for AP association + DHCP.
    for (int i = 0; i < 80; ++i)
    {
        if (sceNetApctlGetState(&state) < 0)
            return false;
        if (state == PSP_NET_APCTL_STATE_GOT_IP)
            break;
        sceKernelDelayThread(100 * 1000);
    }
    if (state != PSP_NET_APCTL_STATE_GOT_IP)
        return false;

    s_netReady = true;
    return true;
}

bool resolveHost(const std::string &host, struct in_addr &outAddr)
{
    if (host.empty())
        return false;

    // Fast path for dotted-quad IPv4 addresses (LAN / PS2 crossplay).
    if (inet_aton(host.c_str(), &outAddr) != 0)
        return true;

    int rid = -1;
    char buf[1024];
    if (sceNetResolverCreate(&rid, buf, sizeof(buf)) < 0)
        return false;

    const int rc = sceNetResolverStartNtoA(rid, host.c_str(), &outAddr, 2, 3);
    sceNetResolverDelete(rid);
    return rc >= 0;
}

void applyRecvTimeout(int fd, int timeoutMs)
{
    if (fd < 0)
        return;
    // PSP expects 32-bit tv_sec/tv_usec (not newlib's 64-bit time_t struct timeval).
    struct SceNetInetTimeval tv{};
    if (timeoutMs > 0)
    {
        tv.tv_sec = static_cast<std::uint32_t>(timeoutMs / 1000);
        tv.tv_usec = static_cast<std::uint32_t>((timeoutMs % 1000) * 1000);
    }
    sceNetInetSetsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}

class PspSocket final : public JavaNetwork::Socket
{
public:
    ~PspSocket() override { close(); }

    bool connect(const std::string &host, int port) override
    {
        close();
        if (!ensurePspNetwork())
            return false;

        struct in_addr addr{};
        if (!resolveHost(host, addr))
            return false;

        const int fd = sceNetInetSocket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0)
            return false;

        int noDelay = 1;
        sceNetInetSetsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &noDelay, sizeof(noDelay));

        struct sockaddr_in sin{};
        sin.sin_len = sizeof(sin);
        sin.sin_family = AF_INET;
        sin.sin_port = htons(static_cast<uint16_t>(port));
        sin.sin_addr = addr;

        if (sceNetInetConnect(fd, reinterpret_cast<const struct sockaddr *>(&sin), sizeof(sin)) < 0)
        {
            sceNetInetClose(fd);
            return false;
        }

        fd_ = fd;
        remoteAddress_ = host + ":" + std::to_string(port);
        if (timeoutMs_ > 0)
            applyRecvTimeout(fd_, timeoutMs_);
        return true;
    }

    int read(char *buffer, int length) override
    {
        if (fd_ < 0 || !buffer || length <= 0)
            return -1;
        const size_t got = sceNetInetRecv(fd_, buffer, static_cast<size_t>(length), 0);
        const auto signedGot = static_cast<ssize_t>(got);
        if (signedGot > 0)
            receivedBytes_ += static_cast<std::size_t>(signedGot);
        return static_cast<int>(signedGot);
    }

    bool write(const char *buffer, int length) override
    {
        if (fd_ < 0 || (!buffer && length > 0))
            return false;
        int sentTotal = 0;
        while (sentTotal < length)
        {
            const size_t sent = sceNetInetSend(fd_, buffer + sentTotal, static_cast<size_t>(length - sentTotal), 0);
            const auto signedSent = static_cast<ssize_t>(sent);
            if (signedSent <= 0)
                return false;
            sentTotal += static_cast<int>(signedSent);
            sentBytes_ += static_cast<std::size_t>(signedSent);
        }
        return true;
    }

    bool flush() override { return fd_ >= 0; }

    void interruptRead() override { close(); }

    void setReadTimeout(int timeoutMs) override
    {
        timeoutMs_ = timeoutMs;
        if (fd_ >= 0)
            applyRecvTimeout(fd_, timeoutMs_);
    }

    void close() override
    {
        if (fd_ >= 0)
        {
            sceNetInetClose(fd_);
            fd_ = -1;
        }
    }

    std::string getRemoteSocketAddress() const override { return remoteAddress_; }
    std::size_t getReceivedByteCount() const override { return receivedBytes_; }
    std::size_t getSentByteCount() const override { return sentBytes_; }

private:
    int fd_ = -1;
    int timeoutMs_ = 0;
    std::string remoteAddress_;
    std::size_t receivedBytes_ = 0;
    std::size_t sentBytes_ = 0;
};

class PspUdpSocket final : public JavaNetwork::UdpSocket
{
public:
    ~PspUdpSocket() override { close(); }

    bool connect(const std::string &host, int port) override
    {
        close();
        if (!ensurePspNetwork())
            return false;

        struct in_addr addr{};
        if (!resolveHost(host, addr))
            return false;

        const int fd = sceNetInetSocket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0)
            return false;

        struct sockaddr_in sin{};
        sin.sin_len = sizeof(sin);
        sin.sin_family = AF_INET;
        sin.sin_port = htons(static_cast<uint16_t>(port));
        sin.sin_addr = addr;

        if (sceNetInetConnect(fd, reinterpret_cast<const struct sockaddr *>(&sin), sizeof(sin)) < 0)
        {
            sceNetInetClose(fd);
            return false;
        }

        fd_ = fd;
        if (timeoutMs_ > 0)
            applyRecvTimeout(fd_, timeoutMs_);
        return true;
    }

    int recvPacket(void *buffer, int maxLength) override
    {
        if (fd_ < 0 || !buffer || maxLength <= 0)
            return -1;
        const size_t got = sceNetInetRecv(fd_, buffer, static_cast<size_t>(maxLength), 0);
        const auto signedGot = static_cast<ssize_t>(got);
        if (signedGot < 0)
            return 0; // Treat timeout / transient recv error cleanly as 0-byte timeout.
        return static_cast<int>(signedGot);
    }

    bool sendPacket(const void *data, int length) override
    {
        if (fd_ < 0 || !data || length <= 0)
            return false;
        const size_t sent = sceNetInetSend(fd_, data, static_cast<size_t>(length), 0);
        return static_cast<ssize_t>(sent) == length;
    }

    void setReadTimeout(int timeoutMs) override
    {
        timeoutMs_ = timeoutMs;
        if (fd_ >= 0)
            applyRecvTimeout(fd_, timeoutMs_);
    }

    void close() override
    {
        if (fd_ >= 0)
        {
            sceNetInetClose(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_ = -1;
    int timeoutMs_ = 0;
};

class PspSocketInBuf final : public std::streambuf
{
public:
    explicit PspSocketInBuf(JavaNetwork::Socket &socket) : socket_(socket), buf_(2048)
    {
        setg(buf_.data(), buf_.data(), buf_.data());
    }

protected:
    int_type underflow() override
    {
        if (gptr() < egptr())
            return traits_type::to_int_type(*gptr());
        const int n = socket_.read(buf_.data(), static_cast<int>(buf_.size()));
        if (n <= 0)
            return traits_type::eof();
        setg(buf_.data(), buf_.data(), buf_.data() + n);
        return traits_type::to_int_type(*gptr());
    }

private:
    JavaNetwork::Socket &socket_;
    std::vector<char> buf_;
};

class PspSocketOutBuf final : public std::streambuf
{
public:
    explicit PspSocketOutBuf(JavaNetwork::Socket &socket) : socket_(socket), buf_(2048)
    {
        setp(buf_.data(), buf_.data() + buf_.size());
    }

    ~PspSocketOutBuf() override { sync(); }

protected:
    int_type overflow(int_type ch) override
    {
        if (sync() != 0)
            return traits_type::eof();
        if (!traits_type::eq_int_type(ch, traits_type::eof()))
        {
            *pptr() = traits_type::to_char_type(ch);
            pbump(1);
        }
        return ch;
    }

    int sync() override
    {
        const std::ptrdiff_t pending = pptr() - pbase();
        if (pending <= 0)
            return 0;
        const bool ok = socket_.write(pbase(), static_cast<int>(pending));
        setp(buf_.data(), buf_.data() + buf_.size());
        return ok ? 0 : -1;
    }

private:
    JavaNetwork::Socket &socket_;
    std::vector<char> buf_;
};

class PspSocketIStream final : public std::istream
{
public:
    explicit PspSocketIStream(JavaNetwork::Socket &socket) : std::istream(nullptr), buf_(socket)
    {
        rdbuf(&buf_);
    }

private:
    PspSocketInBuf buf_;
};

class PspSocketOStream final : public std::ostream
{
public:
    explicit PspSocketOStream(JavaNetwork::Socket &socket) : std::ostream(nullptr), buf_(socket)
    {
        rdbuf(&buf_);
    }

private:
    PspSocketOutBuf buf_;
};
} // namespace

namespace JavaNetwork
{

bool readUrl(const std::string &, std::vector<unsigned char> &)
{
    return false;
}

int getResponseCode(const std::string &)
{
    return 404;
}

bool postUrl(const std::string &, const std::string &,
             const std::string &, std::vector<unsigned char> &)
{
    return false;
}

std::string getPspLastNetError()
{
    return s_lastNetError;
}

bool openPspNetconfDialog()
{
    s_lastNetError.clear();
    if (!ensurePspNetModules())
        return false;

    void *geList = renderPspSuspendGuForDialog();
    if (geList == nullptr)
    {
        recordNetError("suspendGu", -1);
        return false;
    }

    pspUtilityNetconfData data;
    std::memset(&data, 0, sizeof(data));
    data.base.size = sizeof(data);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &data.base.language);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_UNKNOWN, &data.base.buttonSwap);
    data.base.graphicsThread = 0x11;
    data.base.accessThread = 0x13;
    data.base.fontThread = 0x12;
    data.base.soundThread = 0x10;
    data.action = PSP_NETCONF_ACTION_CONNECTAP;
    data.hotspot = 0;
    data.wifisp = 0;

    const int initRet = sceUtilityNetconfInitStart(&data);
    if (initRet < 0)
    {
        recordNetError("initStart", initRet);
        renderPspResumeGuAfterDialog();
        return false;
    }

    bool done = false;
    bool shutdownStarted = false;
    while (!done)
    {
        sceGuStart(GU_DIRECT, geList);
        sceGuClearColor(0xFF101010u);
        sceGuClear(GU_COLOR_BUFFER_BIT);
        sceGuFinish();
        sceGuSync(0, 0);

        const int status = sceUtilityNetconfGetStatus();
        switch (status)
        {
        case PSP_UTILITY_DIALOG_VISIBLE:
            sceUtilityNetconfUpdate(1);
            break;
        case PSP_UTILITY_DIALOG_QUIT:
            if (!shutdownStarted)
            {
                sceUtilityNetconfShutdownStart();
                shutdownStarted = true;
            }
            break;
        case PSP_UTILITY_DIALOG_FINISHED:
            if (!shutdownStarted)
            {
                sceUtilityNetconfShutdownStart();
                shutdownStarted = true;
            }
            sceUtilityNetconfUpdate(1);
            break;
        case PSP_UTILITY_DIALOG_NONE:
            done = true;
            break;
        default:
            break;
        }

        sceDisplayWaitVblankStart();
        sceGuSwapBuffers();
    }

    renderPspResumeGuAfterDialog();

    if (data.base.result < 0)
        recordNetError("result", data.base.result);

    int state = 0;
    if (sceNetApctlGetState(&state) >= 0 && state == PSP_NET_APCTL_STATE_GOT_IP)
    {
        s_netReady = true;
        return true;
    }
    if (s_lastNetError.empty())
        recordNetError("apctlState", state);
    return false;
}

std::unique_ptr<Socket> createSocket()
{
    return std::make_unique<PspSocket>();
}

std::unique_ptr<UdpSocket> createUdpSocket()
{
    return std::make_unique<PspUdpSocket>();
}

std::unique_ptr<std::istream> createInputStream(Socket &socket)
{
    return std::make_unique<PspSocketIStream>(socket);
}

std::unique_ptr<std::ostream> createOutputStream(Socket &socket)
{
    return std::make_unique<PspSocketOStream>(socket);
}

} // namespace JavaNetwork

#endif // PSP_PLATFORM

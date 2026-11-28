// libSceHttp transport for the PS4 build.
#pragma once
#include <string>

#include "../../downloads/http_client.h"

namespace op {

class Ps4Http : public IHttpClient {
public:
    ~Ps4Http() override;
    bool Init(std::string* err);          // loads Net/Ssl/Http system modules and creates the contexts
    HttpResponse Get(const HttpRequest& req, const ByteSink& sink) override;
private:
    int httpCtx_ = -1, sslCtx_ = -1, netPool_ = -1;
    bool ready_ = false;
};

}  // namespace op

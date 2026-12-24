#define _POSIX_C_SOURCE 199309L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "app.h"
#include "log.h"

int logfun(char *msg)
{
  struct timespec ts;

  clock_gettime(CLOCK_REALTIME, &ts);

  struct tm *tminfo = localtime(&ts.tv_sec);

  char timebuf[32];
  strftime(timebuf, sizeof(timebuf), "[%Y-%m-%d %H:%M:%S", tminfo);

  int subsec = (int)(ts.tv_nsec / 100000);

  printf("%s:%04d] ", timebuf, subsec);
  printf("%s\n", msg);
  fflush(stdout);
  return 0;
}

static const char *MAIN_CONFIGPATH(int argc, char **argv)
{
  for(int i = 1; i + 1 < argc; i++)
  {
    if(strcmp(argv[i], "--config") == 0)
    {
      return argv[i + 1];
    }
  }
  const char *envpath = getenv("SUBWORLDS_CONFIG");
  if(envpath && envpath[0])
  {
    return envpath;
  }
  return "subworlds.conf";
}

int main(int argc, char **argv)
{
  LOG_CREATE(FALSE, FALSE, FALSE, logfun);

  CONFIG *config = CONFIG_CREATE(MAIN_CONFIGPATH(argc, argv));
  if(!config)
  {
    E("config kon niet worden gemaakt");
    LOG_DESTROY();
    return 1;
  }

  APP *app = APP_CREATE(config);
  if(!app)
  {
    E("app kon niet worden gemaakt");
    CONFIG_DESTROY(config);
    LOG_DESTROY();
    return 1;
  }

  APP_RUN(app);

  APP_DESTROY(app);
  CONFIG_DESTROY(config);
  LOG_DESTROY();
  return 0;
}

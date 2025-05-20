include ../test_defines.mk
# define vars if they are undefined
OBJDIR := $(if $(OBJDIR),$(OBJDIR),../../output/$(MACHINE)/coverage)
RESULTSDIR := $(if $(RESULTSDIR),$(RESULTSDIR),RESULTSDIR)
TARGET = run_test
SOURCES += $(wildcard $(TEST_SRCDIR)/*.c)
OBJECTS = $(addprefix $(OBJDIR)/,$(notdir $(SOURCES:.c=.o)))
OVERRIDEFUNCS =  -Wl,--wrap=send_http_request -Wl,--wrap=thread_get_dm
include ../test_targets.mk

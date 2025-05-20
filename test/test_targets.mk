all: $(TARGET)
run: $(TARGET)
	set -o pipefail; valgrind --leak-check=full --error-exitcode=1 ./$< 2>&1 | tee -a $(OBJDIR)/unit_test_results.txt;
$(TARGET): $(OBJECTS)
	echo $(OBJECTS)
	echo $(SOURCES)
	$(CC) -o $@ $(OBJECTS) $(LDFLAGS) $(OVERRIDEFUNCS)
-include $(OBJECTS:.o=.d)
$(OBJDIR)/%.o: $(TEST_SRCDIR)/%.c | $(OBJDIR)/
	$(CC) $(CFLAGS) -c -o $@ $<
	@$(CC) $(CFLAGS) -MM -MP -MT '$(@) $(@:.o=.d)' -MF $(@:.o=.d) $(<)
$(OBJDIR)/%.o: $(SRCDIR)/%.c | $(OBJDIR)/
	$(CC) $(CFLAGS) -include ../include/unit_test_trace.h -c -o $@ $<
	@$(CC) $(CFLAGS) -MM -MP -MT '$(@) $(@:.o=.d)' -MF $(@:.o=.d) $(<)
$(OBJDIR)/%.o: $(COMMON_SRCDIR)/%.c | $(OBJDIR)/
	$(CC) $(CFLAGS) -c -o $@ $<
	@$(CC) $(CFLAGS) -MM -MP -MT '$(@) $(@:.o=.d)' -MF $(@:.o=.d) $(<)
$(OBJDIR)/:
	mkdir -p $@
clean:
	rm -f $(TARGET) $(OBJDIR)/* 
.PHONY: clean $(OBJDIR)/

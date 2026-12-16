#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <structmember.h>

#include <string.h>

#include <forma.h>

/* Native calls retain the GIL. NumPy users synchronize access to borrowed memory. */
typedef struct {
  PyObject_HEAD

  EchoRuntime *echo;
  FormaRuntime    *runtime;
  Py_ssize_t       documents;
  int              initialized;
} FPyRuntime;

typedef struct {
  PyObject_HEAD

  FPyRuntime *owner;
  FormaHandle    *handle;
  Py_ssize_t      spans;
  int             writable;
  int             initialized;
} FPyDocument;

typedef struct {
  PyObject_HEAD

  FPyDocument       *owner;
  void              *data;
  Py_ssize_t         bytes;
  Py_ssize_t         count;
  Py_ssize_t         stride;
  Py_ssize_t         exports;
  unsigned long long start;
  int                readonly;
} FPySpan;

static PyTypeObject fpy_runtime_type;
static PyTypeObject fpy_document_type;
static PyTypeObject fpy_span_type;
static PyObject    *fpy_error_type;

/* Copy errors immediately: Nexus owns and may reuse the native error slots. */
static int fpy_check(NexusError *error) {
  PyObject  *exception;
  PyObject  *code;
  uint_large printed;
  char       text[4096];

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    return 1;
  }

  printed = nexus_program_errors_error_print(error, text, sizeof(text));
  (void)printed;

  exception = PyObject_CallFunction(fpy_error_type, "s", text);
  code      = PyLong_FromUnsignedLongLong((unsigned long long)error->code);

  if (exception != NULL && code != NULL && PyObject_SetAttrString(exception, "code", code) == 0) {
    PyErr_SetObject(fpy_error_type, exception);
  }

  Py_XDECREF(code);
  Py_XDECREF(exception);

  return 0;
}

static int fpy_runtime_ready(FPyRuntime *self) {
  if (self->runtime == NULL) {
    PyErr_SetString(PyExc_ValueError, "runtime is closed");
    return 0;
  }

  return 1;
}

static int fpy_document_ready(FPyDocument *self, int mutation) {
  if (self->handle == NULL) {
    PyErr_SetString(PyExc_ValueError, "document is closed");
    return 0;
  }

  if (mutation && self->spans != 0) {
    PyErr_SetString(PyExc_BufferError, "release every span and derived buffer before changing or saving the document");
    return 0;
  }

  if (mutation == 1 && !self->writable) {
    PyErr_SetString(PyExc_PermissionError, "document is read-only");
    return 0;
  }

  return 1;
}

static int fpy_type(FPyRuntime *runtime, PyObject *value, FormaTypeDefinitionID *out, FormaTypeDefinition *definition) {
  unsigned long id;
  const char   *name;

  if (!fpy_runtime_ready(runtime)) {
    return 0;
  }

  if (PyUnicode_Check(value)) {
    name = PyUnicode_AsUTF8(value);
    if (name == NULL) {
      return 0;
    }

    if (PyUnicode_FindChar(value, 0, 0, PyUnicode_GET_LENGTH(value), 1) >= 0) {
      PyErr_SetString(PyExc_ValueError, "type name contains NUL");
      return 0;
    }

    if (!forma_runtime_type_definition_id_find(runtime->runtime, name, out)) {
      PyErr_SetObject(PyExc_KeyError, value);
      return 0;
    }
  } else {
    if (!PyLong_Check(value) || PyBool_Check(value)) {
      PyErr_SetString(PyExc_TypeError, "type must be a name or integer ID");
      return 0;
    }

    id = PyLong_AsUnsignedLong(value);
    if (PyErr_Occurred()) {
      return 0;
    }

    if (id >= FORMA_TYPE_DEFINITIONS_REGISTERED_MAX) {
      PyErr_SetString(PyExc_OverflowError, "type ID exceeds uint16 range");
      return 0;
    }

    *out = (FormaTypeDefinitionID)id;
  }

  return fpy_check(forma_runtime_type_definition_get(runtime->runtime, *out, definition));
}

static int fpy_struct(FPyDocument *self, PyObject *value, FormaTypeDefinitionID *out, FormaTypeDefinition *definition) {
  if (!fpy_type(self->owner, value, out, definition)) {
    return 0;
  }

  if (definition->definition_kind != FTDK_STRUCT || definition->size == 0U) {
    PyErr_SetString(PyExc_TypeError, "a table needs a defined struct type");
    return 0;
  }

  return 1;
}

/* Raw writes must never forge a text/list descriptor, union tag or reference. */
static int fpy_plain(FormaRuntime *runtime, FormaTypeDefinitionID type, unsigned int depth) {
  FormaTypeDefinition definition;
  uint16              i;

  if (depth > 256U) {
    PyErr_SetString(PyExc_TypeError, "buffer layout nesting exceeds 256 levels");
    return 0;
  }

  if (!fpy_check(forma_runtime_type_definition_get(runtime, type, &definition))) {
    return 0;
  }

  if (definition.definition_kind == FTDK_ALIAS) {
    return fpy_plain(runtime, definition.info.alias.alias_of, depth + 1U);
  }

  if (definition.representation <= FFR_REAL64 || definition.representation == FFR_ENUM || definition.representation == FFR_OPAQUE) {
    return 1;
  }

  if (definition.definition_kind == FTDK_ARRAY) {
    return fpy_plain(runtime, definition.info.array.element, depth + 1U);
  }

  if (definition.definition_kind == FTDK_STRUCT) {
    for (i = 0U; i < definition.info.t_struct.ordered_fields_count; i++) {
      if (!fpy_plain(runtime, definition.info.t_struct.ordered_fields[i].type_definition_id, depth + 1U)) {
        return 0;
      }
    }

    return 1;
  }

  PyErr_SetString(PyExc_TypeError, "raw buffers support numbers, enums, opaque bytes, fixed arrays and structs of those types");
  return 0;
}

static int fpy_index(PyObject *value, FormaRecordIndex *out) {
  unsigned long long index;

  if (!PyLong_Check(value) || PyBool_Check(value)) {
    PyErr_SetString(PyExc_TypeError, "record index must be an integer");
    return 0;
  }

  index = PyLong_AsUnsignedLongLong(value);
  if (PyErr_Occurred()) {
    return 0;
  }

  *out = (FormaRecordIndex)index;
  if ((unsigned long long)*out != index) {
    PyErr_SetString(PyExc_OverflowError, "record index exceeds this Forma build's range");
    return 0;
  }

  return 1;
}

static int fpy_runtime_init(FPyRuntime *self, PyObject *args, PyObject *keywords) {
  static char *names[] = {NULL};

  if (!PyArg_ParseTupleAndKeywords(args, keywords, ":Runtime", names)) {
    return -1;
  }

  if (self->initialized) {
    PyErr_SetString(PyExc_ValueError, "runtime is already initialized");
    return -1;
  }

  if (!fpy_check(echo_runtime_create(NULL, &self->echo))) {
    return -1;
  }

  self->runtime     = forma_runtime_create(self->echo, NULL);
  self->initialized = 1;
  return 0;
}

static void fpy_runtime_release(FPyRuntime *self) {
  if (self->runtime != NULL) {
    forma_runtime_destroy(self->runtime);
    self->runtime = NULL;
  }

  if (self->echo != NULL) {
    NexusError *error = echo_runtime_close(self->echo);
    (void)error;
    echo_runtime_destroy(self->echo);
    self->echo = NULL;
  }
}

static void fpy_runtime_dealloc(FPyRuntime *self) {
  fpy_runtime_release(self);
  Py_TYPE(self)->tp_free((PyObject *)self);
}

static PyObject *fpy_runtime_close(FPyRuntime *self, PyObject *unused) {
  (void)unused;

  if (self->documents != 0) {
    PyErr_SetString(PyExc_BufferError, "close every document before closing the runtime");
    return NULL;
  }

  fpy_runtime_release(self);
  Py_RETURN_NONE;
}

static PyObject *fpy_runtime_register(FPyRuntime *self, PyObject *args) {
  const char *source;

  if (!PyArg_ParseTuple(args, "s:register", &source) || !fpy_runtime_ready(self)) {
    return NULL;
  }

  if (!fpy_check(forma_parser_declarations_register(self->runtime, source, NULL))) {
    return NULL;
  }

  Py_RETURN_NONE;
}

static PyObject *fpy_runtime_definition(FPyRuntime *self, PyObject *value) {
  FormaTypeDefinitionID type;
  FormaTypeDefinition   definition;
  PyObject             *result;
  PyObject             *fields;
  PyObject             *item;
  uint16                i;

  if (!fpy_type(self, value, &type, &definition)) {
    return NULL;
  }

  result = Py_BuildValue("{s:i,s:s,s:i,s:i,s:I,s:I,s:(),s:i,s:i}", "id", (int)type, "name", definition.definition_name, "kind",
                         (int)definition.definition_kind, "representation", (int)definition.representation, "size", definition.size, "alignment",
                         definition.alignment, "fields", "element", 0, "count", 0);
  if (result == NULL) {
    return NULL;
  }

  if (definition.definition_kind == FTDK_STRUCT || definition.definition_kind == FTDK_UNION) {
    fields = PyTuple_New(definition.info.t_struct.ordered_fields_count);
    if (fields == NULL) {
      Py_DECREF(result);
      return NULL;
    }

    for (i = 0U; i < definition.info.t_struct.ordered_fields_count; i++) {
      item = Py_BuildValue("(siI)", definition.info.t_struct.ordered_fields[i].name,
                           (int)definition.info.t_struct.ordered_fields[i].type_definition_id, definition.info.t_struct.offsets[i]);
      if (item == NULL) {
        Py_DECREF(fields);
        Py_DECREF(result);
        return NULL;
      }

      PyTuple_SET_ITEM(fields, i, item);
    }

    if (PyDict_SetItemString(result, "fields", fields) < 0) {
      Py_DECREF(fields);
      Py_DECREF(result);
      return NULL;
    }

    Py_DECREF(fields);
  } else if (definition.definition_kind == FTDK_ALIAS || definition.definition_kind == FTDK_ARRAY) {
    int element = definition.definition_kind == FTDK_ALIAS ? definition.info.alias.alias_of : definition.info.array.element;
    item        = PyLong_FromLong(element);
    if (item == NULL || PyDict_SetItemString(result, "element", item) < 0) {
      Py_XDECREF(item);
      Py_DECREF(result);
      return NULL;
    }
    Py_DECREF(item);

    if (definition.definition_kind == FTDK_ARRAY) {
      item = PyLong_FromUnsignedLong(definition.info.array.count);
      if (item == NULL || PyDict_SetItemString(result, "count", item) < 0) {
        Py_XDECREF(item);
        Py_DECREF(result);
        return NULL;
      }
      Py_DECREF(item);
    }
  }

  return result;
}

static int fpy_document_init(FPyDocument *self, PyObject *args, PyObject *keywords) {
  static char        *names[] = {"runtime", "path", "mode", "full_verification", "allow_data_loss", NULL};
  FPyRuntime         *runtime;
  const char         *path = NULL;
  const char         *mode = "r";
  int                 full = 1;
  int                 loss = 0;
  FormaOpenDescriptor descriptor;

  if (!PyArg_ParseTupleAndKeywords(args, keywords, "O!|zspp:Document", names, &fpy_runtime_type, &runtime, &path, &mode, &full, &loss)) {
    return -1;
  }

  if (self->initialized) {
    PyErr_SetString(PyExc_ValueError, "document is already initialized");
    return -1;
  }

  if (!fpy_runtime_ready(runtime)) {
    return -1;
  }

  if (strcmp(mode, "r") == 0) {
    descriptor.mode = FOM_READ;
  } else if (strcmp(mode, "r+") == 0) {
    descriptor.mode = FOM_WRITE;
  } else if (strcmp(mode, "a") == 0) {
    descriptor.mode = FOM_CREATE;
  } else {
    PyErr_SetString(PyExc_ValueError, "mode must be 'r', 'r+' or 'a'");
    return -1;
  }

  descriptor.verification    = full ? FVL_FULL : FVL_STRUCTURE;
  descriptor.allow_data_loss = (boolean)loss;

  if (path == NULL) {
    self->handle = forma_handle_create(runtime->runtime);
  } else if (!fpy_check(forma_handle_open(runtime->runtime, path, &descriptor, &self->handle))) {
    return -1;
  }

  self->writable = path == NULL || descriptor.mode != FOM_READ;
  self->owner    = (FPyRuntime *)Py_NewRef((PyObject *)runtime);
  runtime->documents++;
  self->initialized = 1;

  return 0;
}

static void fpy_document_release(FPyDocument *self) {
  if (self->handle != NULL) {
    forma_handle_destroy(self->handle);
    self->handle = NULL;
    self->owner->documents--;
  }

  Py_CLEAR(self->owner);
}

static void fpy_document_dealloc(FPyDocument *self) {
  fpy_document_release(self);
  Py_TYPE(self)->tp_free((PyObject *)self);
}

static PyObject *fpy_document_close(FPyDocument *self, PyObject *unused) {
  (void)unused;

  if (self->spans != 0) {
    PyErr_SetString(PyExc_BufferError, "release every span and derived buffer before closing the document");
    return NULL;
  }

  fpy_document_release(self);
  Py_RETURN_NONE;
}

static PyObject *fpy_document_commit(FPyDocument *self, PyObject *unused) {
  (void)unused;

  if (!fpy_document_ready(self, 1) || !fpy_check(forma_handle_commit(self->handle))) {
    return NULL;
  }

  Py_RETURN_NONE;
}

static PyObject *fpy_document_save_as(FPyDocument *self, PyObject *args) {
  const char *path;

  if (!PyArg_ParseTuple(args, "s:save_as", &path) || !fpy_document_ready(self, 2)) {
    return NULL;
  }

  if (!fpy_check(forma_handle_save_as(self->handle, path))) {
    return NULL;
  }

  Py_RETURN_NONE;
}

static PyObject *fpy_document_verify(FPyDocument *self, PyObject *unused) {
  (void)unused;

  if (!fpy_document_ready(self, 0) || !fpy_check(forma_verify_handle(self->handle))) {
    return NULL;
  }

  Py_RETURN_NONE;
}

static PyObject *fpy_document_counts(FPyDocument *self, PyObject *value) {
  FormaTypeDefinitionID type;
  FormaTypeDefinition   definition;

  if (!fpy_document_ready(self, 0) || !fpy_struct(self, value, &type, &definition)) {
    return NULL;
  }

  return Py_BuildValue("(KK)", (unsigned long long)forma_table_record_count_get(self->handle, type),
                       (unsigned long long)forma_table_slot_count_get(self->handle, type));
}

static PyObject *fpy_document_append(FPyDocument *self, PyObject *value) {
  FormaTypeDefinitionID type;
  FormaTypeDefinition   definition;
  FormaRecordIndex      index;

  if (!fpy_document_ready(self, 1) || !fpy_struct(self, value, &type, &definition)) {
    return NULL;
  }

  if (!fpy_check(forma_table_record_append(self->handle, type, &index))) {
    return NULL;
  }

  return PyLong_FromUnsignedLongLong((unsigned long long)index);
}

static PyObject *fpy_document_extend(FPyDocument *self, PyObject *args) {
  PyObject             *value;
  PyObject             *source;
  Py_buffer             buffer;
  FormaTypeDefinitionID type;
  FormaTypeDefinition   definition;
  FormaRecordIndex      index;
  FormaRecordIndex      count;
  Py_ssize_t            records;
  int                   ok;

  if (!PyArg_ParseTuple(args, "OO:extend", &value, &source) || !fpy_document_ready(self, 1) || !fpy_struct(self, value, &type, &definition) ||
      !fpy_plain(self->owner->runtime, type, 0U)) {
    return NULL;
  }

  if (PyObject_GetBuffer(source, &buffer, PyBUF_CONTIG_RO) < 0) {
    return NULL;
  }

  /* A Python __buffer__ implementation can reenter and close this document. */
  if (!fpy_document_ready(self, 1) || !fpy_struct(self, value, &type, &definition) || !fpy_plain(self->owner->runtime, type, 0U)) {
    PyBuffer_Release(&buffer);
    return NULL;
  }

  records = buffer.len / definition.size;
  count   = (FormaRecordIndex)records;
  if (buffer.len % definition.size != 0 || (unsigned long long)count != (unsigned long long)records || records == 0) {
    PyBuffer_Release(&buffer);
    PyErr_SetString(PyExc_ValueError, "buffer must contain a positive, representable number of whole records");
    return NULL;
  }

  ok = fpy_check(forma_table_records_append(self->handle, type, buffer.buf, count, &index));
  PyBuffer_Release(&buffer);
  if (!ok) {
    return NULL;
  }

  return PyLong_FromUnsignedLongLong((unsigned long long)index);
}

static int fpy_record_args(FPyDocument *self, PyObject *value, PyObject *index_value, FormaTypeDefinitionID *type, FormaRecordIndex *index) {
  FormaTypeDefinition definition;

  if (!fpy_document_ready(self, 0) || !fpy_struct(self, value, type, &definition) || !fpy_index(index_value, index)) {
    return 0;
  }

  if (!forma_table_record_is_live(self->handle, *type, *index)) {
    PyErr_SetString(PyExc_IndexError, "record is missing or removed");
    return 0;
  }

  return 1;
}

static PyObject *fpy_document_remove(FPyDocument *self, PyObject *args) {
  PyObject             *value;
  PyObject             *index_value;
  FormaTypeDefinitionID type;
  FormaRecordIndex      index;

  if (!PyArg_ParseTuple(args, "OO:remove", &value, &index_value) || !fpy_document_ready(self, 1) ||
      !fpy_record_args(self, value, index_value, &type, &index)) {
    return NULL;
  }

  if (!fpy_check(forma_table_record_remove(self->handle, type, index))) {
    return NULL;
  }

  Py_RETURN_NONE;
}

static PyObject *fpy_document_is_live(FPyDocument *self, PyObject *args) {
  PyObject             *value;
  PyObject             *index_value;
  FormaTypeDefinitionID type;
  FormaTypeDefinition   definition;
  FormaRecordIndex      index;

  if (!PyArg_ParseTuple(args, "OO:is_live", &value, &index_value) || !fpy_document_ready(self, 0) || !fpy_struct(self, value, &type, &definition) ||
      !fpy_index(index_value, &index)) {
    return NULL;
  }

  return PyBool_FromLong(forma_table_record_is_live(self->handle, type, index));
}

/* Dotted struct fields only: field_resolve reports invalid names instead of asserting. */
static PyObject *fpy_document_get(FPyDocument *self, PyObject *args) {
  PyObject             *value;
  PyObject             *index_value;
  const char           *path;
  FormaTypeDefinitionID type;
  FormaRecordIndex      index;
  FormaField            field;
  const void           *record;
  const char           *text;

  if (!PyArg_ParseTuple(args, "OOs:get", &value, &index_value, &path) || !fpy_record_args(self, value, index_value, &type, &index) ||
      !fpy_check(forma_field_resolve(self->owner->runtime, type, path, &field))) {
    return NULL;
  }

  record = forma_table_record_get(self->handle, type, index);
  if (field.representation <= FFR_UINT64) {
    return PyLong_FromUnsignedLongLong((unsigned long long)forma_field_uint_get(record, field));
  }

  if (field.representation <= FFR_INT64 || field.representation == FFR_ENUM) {
    return PyLong_FromLongLong((long long)forma_field_int_get(record, field));
  }

  if (field.representation == FFR_REAL32 || field.representation == FFR_REAL64) {
    return PyFloat_FromDouble(forma_field_real_get(record, field));
  }

  if (field.representation == FFR_TEXT) {
    text = forma_field_text_get(self->handle, record, field);
    if (text == NULL) {
      PyErr_SetString(fpy_error_type, "invalid text descriptor");
      return NULL;
    }

    return PyUnicode_DecodeUTF8(text, (Py_ssize_t)strlen(text), "strict");
  }

  PyErr_SetString(PyExc_TypeError, "get supports numeric, enum and text fields");
  return NULL;
}

static PyObject *fpy_document_set(FPyDocument *self, PyObject *args) {
  PyObject             *value;
  PyObject             *index_value;
  PyObject             *input;
  const char           *path;
  const char           *text;
  Py_ssize_t            length;
  FormaTypeDefinitionID type;
  FormaRecordIndex      index;
  FormaField            field;
  void                 *record;
  unsigned long long    unsigned_value = 0;
  long long             signed_value   = 0;
  double                real_value     = 0;

  if (!PyArg_ParseTuple(args, "OOsO:set", &value, &index_value, &path, &input) || !fpy_document_ready(self, 1) ||
      !fpy_record_args(self, value, index_value, &type, &index) || !fpy_check(forma_field_resolve(self->owner->runtime, type, path, &field))) {
    return NULL;
  }

  if (field.representation <= FFR_UINT64) {
    unsigned_value = PyLong_AsUnsignedLongLong(input);
  } else if (field.representation <= FFR_INT64 || field.representation == FFR_ENUM) {
    signed_value = PyLong_AsLongLong(input);
  } else if (field.representation == FFR_REAL32 || field.representation == FFR_REAL64) {
    real_value = PyFloat_AsDouble(input);
  } else if (field.representation == FFR_TEXT) {
    text = PyUnicode_AsUTF8AndSize(input, &length);
    if (text == NULL) {
      return NULL;
    }

    if ((Py_ssize_t)strlen(text) != length) {
      PyErr_SetString(PyExc_ValueError, "text contains NUL");
      return NULL;
    }

    record = forma_table_record_edit(self->handle, type, index);
    if (!fpy_check(forma_field_text_set(self->handle, record, field, text))) {
      return NULL;
    }

    Py_RETURN_NONE;
  } else {
    PyErr_SetString(PyExc_TypeError, "set supports numeric, enum and text fields");
    return NULL;
  }

  if (PyErr_Occurred()) {
    return NULL;
  }

  /* Numeric conversion can run Python code, so validate again before borrowing. */
  if (!fpy_document_ready(self, 1) || !fpy_record_args(self, value, index_value, &type, &index) ||
      !fpy_check(forma_field_resolve(self->owner->runtime, type, path, &field))) {
    return NULL;
  }

  record = forma_table_record_edit(self->handle, type, index);
  if (field.representation <= FFR_UINT64) {
    forma_field_uint_set(record, field, (uint64)unsigned_value);
  } else if (field.representation <= FFR_INT64 || field.representation == FFR_ENUM) {
    forma_field_int_set(record, field, (int64)signed_value);
  } else {
    forma_field_real_set(record, field, real_value);
  }

  Py_RETURN_NONE;
}

static PyObject *fpy_document_root(FPyDocument *self, PyObject *unused) {
  FormaTypeDefinitionID type;
  FormaRecordIndex      index;
  (void)unused;

  if (!fpy_document_ready(self, 0)) {
    return NULL;
  }

  if (!forma_handle_root_get(self->handle, &type, &index)) {
    Py_RETURN_NONE;
  }

  return Py_BuildValue("(iK)", (int)type, (unsigned long long)index);
}

static PyObject *fpy_document_set_root(FPyDocument *self, PyObject *args) {
  PyObject             *value;
  PyObject             *index_value;
  FormaTypeDefinitionID type;
  FormaRecordIndex      index;

  if (!PyArg_ParseTuple(args, "OO:set_root", &value, &index_value) || !fpy_document_ready(self, 1) ||
      !fpy_record_args(self, value, index_value, &type, &index) || !fpy_check(forma_handle_root_set(self->handle, type, index))) {
    return NULL;
  }

  Py_RETURN_NONE;
}

static void fpy_span_release(FPySpan *self) {
  if (self->owner != NULL) {
    self->owner->spans--;
    Py_CLEAR(self->owner);
  }

  self->data = NULL;
}

static void fpy_span_dealloc(FPySpan *self) {
  fpy_span_release(self);
  Py_TYPE(self)->tp_free((PyObject *)self);
}

static PyObject *fpy_span_close(FPySpan *self, PyObject *unused) {
  (void)unused;

  if (self->exports != 0) {
    PyErr_SetString(PyExc_BufferError, "release every memoryview and NumPy array before closing the span");
    return NULL;
  }

  fpy_span_release(self);
  Py_RETURN_NONE;
}

static int fpy_span_getbuffer(FPySpan *self, Py_buffer *buffer, int flags) {
  if (self->owner == NULL) {
    PyErr_SetString(PyExc_ValueError, "span is closed");
    return -1;
  }

  if (PyBuffer_FillInfo(buffer, (PyObject *)self, self->data, self->bytes, self->readonly, flags) < 0) {
    return -1;
  }

  self->exports++;
  return 0;
}

static void fpy_span_releasebuffer(FPySpan *self, Py_buffer *buffer) {
  (void)buffer;
  self->exports--;
}

static PyObject *fpy_document_span(FPyDocument *self, PyObject *args) {
  PyObject             *value;
  PyObject             *index_value;
  int                   writable = 0;
  FormaTypeDefinitionID type;
  FormaTypeDefinition   definition;
  FormaRecordIndex      index;
  FormaRecordIndex      count;
  const void           *data     = NULL;
  void                 *editable = NULL;
  FPySpan              *span;

  if (!PyArg_ParseTuple(args, "OO|p:span", &value, &index_value, &writable) || !fpy_document_ready(self, 0) ||
      !fpy_struct(self, value, &type, &definition) || !fpy_index(index_value, &index) || !fpy_plain(self->owner->runtime, type, 0U)) {
    return NULL;
  }

  if (writable && !self->writable) {
    PyErr_SetString(PyExc_PermissionError, "document is read-only");
    return NULL;
  }

  /* Bounds and size are checked before marking a writable run dirty. */
  count = forma_table_span_get(self->handle, type, index, &data);
  if ((unsigned long long)count > (unsigned long long)PY_SSIZE_T_MAX / definition.size) {
    PyErr_SetString(PyExc_OverflowError, "span is too large for a Python buffer");
    return NULL;
  }

  if (count == 0U) {
    PyErr_SetString(PyExc_IndexError, "span starts past the table's end");
    return NULL;
  }

  span = PyObject_New(FPySpan, &fpy_span_type);
  if (span == NULL) {
    return NULL;
  }

  if (writable) {
    count = forma_table_span_edit(self->handle, type, index, &editable);
    data  = editable;
  }

  span->owner    = (FPyDocument *)Py_NewRef((PyObject *)self);
  span->data     = writable ? editable : (void *)data;
  span->bytes    = (Py_ssize_t)count * definition.size;
  span->count    = (Py_ssize_t)count;
  span->stride   = definition.size;
  span->exports  = 0;
  span->start    = (unsigned long long)index;
  span->readonly = !writable;
  self->spans++;

  return (PyObject *)span;
}

static PyMethodDef fpy_runtime_methods[] = {
    {
        .ml_name  = "close",
        .ml_meth  = (PyCFunction)fpy_runtime_close,
        .ml_flags = METH_NOARGS,
        .ml_doc   = "Close a runtime after all documents.",
    },
    {
        .ml_name  = "register",
        .ml_meth  = (PyCFunction)fpy_runtime_register,
        .ml_flags = METH_VARARGS,
        .ml_doc   = "Register C-like declarations.",
    },
    {
        .ml_name  = "definition",
        .ml_meth  = (PyCFunction)fpy_runtime_definition,
        .ml_flags = METH_O,
        .ml_doc   = "Snapshot a native type layout.",
    },
    {0},
};

static PyMethodDef fpy_document_methods[] = {
    {
        .ml_name  = "close",
        .ml_meth  = (PyCFunction)fpy_document_close,
        .ml_flags = METH_NOARGS,
        .ml_doc   = "Close without committing.",
    },
    {
        .ml_name  = "commit",
        .ml_meth  = (PyCFunction)fpy_document_commit,
        .ml_flags = METH_NOARGS,
        .ml_doc   = "Commit changed pages atomically.",
    },
    {
        .ml_name  = "save_as",
        .ml_meth  = (PyCFunction)fpy_document_save_as,
        .ml_flags = METH_VARARGS,
        .ml_doc   = "Save a copy to a file.",
    },
    {
        .ml_name  = "verify",
        .ml_meth  = (PyCFunction)fpy_document_verify,
        .ml_flags = METH_NOARGS,
        .ml_doc   = "Fully verify the document.",
    },
    {
        .ml_name  = "counts",
        .ml_meth  = (PyCFunction)fpy_document_counts,
        .ml_flags = METH_O,
        .ml_doc   = "Return live and slot counts.",
    },
    {
        .ml_name  = "append",
        .ml_meth  = (PyCFunction)fpy_document_append,
        .ml_flags = METH_O,
        .ml_doc   = "Append one default record.",
    },
    {
        .ml_name  = "extend",
        .ml_meth  = (PyCFunction)fpy_document_extend,
        .ml_flags = METH_VARARGS,
        .ml_doc   = "Copy compatible raw records into a table.",
    },
    {
        .ml_name  = "remove",
        .ml_meth  = (PyCFunction)fpy_document_remove,
        .ml_flags = METH_VARARGS,
        .ml_doc   = "Remove a live record.",
    },
    {
        .ml_name  = "is_live",
        .ml_meth  = (PyCFunction)fpy_document_is_live,
        .ml_flags = METH_VARARGS,
        .ml_doc   = "Test whether a slot is live.",
    },
    {
        .ml_name  = "get",
        .ml_meth  = (PyCFunction)fpy_document_get,
        .ml_flags = METH_VARARGS,
        .ml_doc   = "Read a dotted scalar field.",
    },
    {
        .ml_name  = "set",
        .ml_meth  = (PyCFunction)fpy_document_set,
        .ml_flags = METH_VARARGS,
        .ml_doc   = "Write a dotted scalar field.",
    },
    {
        .ml_name  = "root",
        .ml_meth  = (PyCFunction)fpy_document_root,
        .ml_flags = METH_NOARGS,
        .ml_doc   = "Return the root type and index, or None.",
    },
    {
        .ml_name  = "set_root",
        .ml_meth  = (PyCFunction)fpy_document_set_root,
        .ml_flags = METH_VARARGS,
        .ml_doc   = "Set the root to a live record.",
    },
    {
        .ml_name  = "span",
        .ml_meth  = (PyCFunction)fpy_document_span,
        .ml_flags = METH_VARARGS,
        .ml_doc   = "Borrow one contiguous run of slots.",
    },
    {0},
};

static PyMethodDef fpy_span_methods[] = {
    {
        .ml_name  = "close",
        .ml_meth  = (PyCFunction)fpy_span_close,
        .ml_flags = METH_NOARGS,
        .ml_doc   = "Release after all exported buffers.",
    },
    {0},
};

static PyMemberDef fpy_span_members[] = {
    {
        .name   = "start",
        .type   = T_ULONGLONG,
        .offset = offsetof(FPySpan, start),
        .flags  = READONLY,
        .doc    = "First slot index.",
    },
    {
        .name   = "count",
        .type   = T_PYSSIZET,
        .offset = offsetof(FPySpan, count),
        .flags  = READONLY,
        .doc    = "Number of slots.",
    },
    {
        .name   = "stride",
        .type   = T_PYSSIZET,
        .offset = offsetof(FPySpan, stride),
        .flags  = READONLY,
        .doc    = "Bytes per slot.",
    },
    {
        .name   = "readonly",
        .type   = T_INT,
        .offset = offsetof(FPySpan, readonly),
        .flags  = READONLY,
        .doc    = "Whether writes are prohibited.",
    },
    {0},
};

static PyBufferProcs fpy_span_buffer = {
    .bf_getbuffer     = (getbufferproc)fpy_span_getbuffer,
    .bf_releasebuffer = (releasebufferproc)fpy_span_releasebuffer,
};

static PyTypeObject fpy_runtime_type = {
    PyVarObject_HEAD_INIT(NULL, 0)

    .tp_name      = "forma._native.Runtime",
    .tp_basicsize = sizeof(FPyRuntime),
    .tp_dealloc   = (destructor)fpy_runtime_dealloc,
    .tp_flags     = Py_TPFLAGS_DEFAULT,
    .tp_methods   = fpy_runtime_methods,
    .tp_init      = (initproc)fpy_runtime_init,
    .tp_new       = PyType_GenericNew,
};

static PyTypeObject fpy_document_type = {
    PyVarObject_HEAD_INIT(NULL, 0)

    .tp_name      = "forma._native.Document",
    .tp_basicsize = sizeof(FPyDocument),
    .tp_dealloc   = (destructor)fpy_document_dealloc,
    .tp_flags     = Py_TPFLAGS_DEFAULT,
    .tp_methods   = fpy_document_methods,
    .tp_init      = (initproc)fpy_document_init,
    .tp_new       = PyType_GenericNew,
};

static PyTypeObject fpy_span_type = {
    PyVarObject_HEAD_INIT(NULL, 0)

    .tp_name      = "forma.Span",
    .tp_basicsize = sizeof(FPySpan),
    .tp_dealloc   = (destructor)fpy_span_dealloc,
    .tp_flags     = Py_TPFLAGS_DEFAULT,
    .tp_methods   = fpy_span_methods,
    .tp_members   = fpy_span_members,
    .tp_as_buffer = &fpy_span_buffer,
};

static PyModuleDef fpy_module = {
    PyModuleDef_HEAD_INIT,

    .m_name = "_native",
    .m_doc  = "Forma's native ownership and buffer boundary.",
    .m_size = -1,
};

PyMODINIT_FUNC PyInit__native(void);

PyMODINIT_FUNC PyInit__native(void) {
  PyObject *module;

  if (forma_record_index_size_get() != sizeof(FormaRecordIndex)) {
    PyErr_SetString(PyExc_ImportError, "Forma record-index ABI mismatch; rebuild the extension with matching FORMA_INDEX_64");
    return NULL;
  }

  if (PyType_Ready(&fpy_runtime_type) < 0 || PyType_Ready(&fpy_document_type) < 0 || PyType_Ready(&fpy_span_type) < 0) {
    return NULL;
  }

  module = PyModule_Create(&fpy_module);
  if (module == NULL) {
    return NULL;
  }

  fpy_error_type = PyErr_NewException("forma.FormaError", PyExc_RuntimeError, NULL);
  if (fpy_error_type == NULL || PyModule_AddObjectRef(module, "FormaError", fpy_error_type) < 0 ||
      PyModule_AddObjectRef(module, "Runtime", (PyObject *)&fpy_runtime_type) < 0 ||
      PyModule_AddObjectRef(module, "Document", (PyObject *)&fpy_document_type) < 0 ||
      PyModule_AddObjectRef(module, "Span", (PyObject *)&fpy_span_type) < 0 ||
      PyModule_AddIntConstant(module, "INDEX_SIZE", (long)sizeof(FormaRecordIndex)) < 0) {
    Py_DECREF(module);
    return NULL;
  }

  return module;
}

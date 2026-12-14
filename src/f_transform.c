#include <nexus.h>

#include "../forma.h"
#include "./f_internal.h"

/* ---------------------------------------------------------------------------- */
/* MATCHING                                                                     */
/* ---------------------------------------------------------------------------- */

/* The name that keeps a type from converting silently: a strict alias's or an opaque's, or none. */
static void f_transform_identity_get(const FormaRuntime *runtime, FormaTypeDefinitionID type, char *out_name) {
  const FormaRuntimeTypeDefinition *definition = forma_runtime_type_get(runtime, type);

  while (definition->definition_kind == FTDK_ALIAS && !definition->info.alias.strict) {
    type       = definition->info.alias.alias_of;
    definition = forma_runtime_type_get(runtime, type);
  }

  if (definition->definition_kind == FTDK_ALIAS || definition->definition_kind == FTDK_OPAQUE) {
    forma_schema_name_get(runtime, type, out_name);
  } else {
    out_name[0] = '\0';
  }
}

static boolean f_transform_identities_match(const FormaRuntime *first, FormaTypeDefinitionID first_type, const FormaRuntime *second,
                                            FormaTypeDefinitionID second_type) {
  char first_name[F_NAME_SIZE_MAX + 32U];
  char second_name[F_NAME_SIZE_MAX + 32U];

  f_transform_identity_get(first, first_type, first_name);
  f_transform_identity_get(second, second_type, second_name);

  return nexus_strings_string_equals(first_name, second_name);
}

static boolean f_transform_names_match(const FormaRuntime *first, FormaTypeDefinitionID first_type, const FormaRuntime *second,
                                       FormaTypeDefinitionID second_type) {
  char first_name[F_NAME_SIZE_MAX + 32U];
  char second_name[F_NAME_SIZE_MAX + 32U];

  forma_schema_name_get(first, first_type, first_name);
  forma_schema_name_get(second, second_type, second_name);

  return nexus_strings_string_equals(first_name, second_name);
}

/* Pairs being compared further up are assumed to match, which ends recursion through lists. */
typedef struct FormaTransformPairs {
  FormaTypeDefinitionID first[F_VALUE_DEPTH_MAX];
  FormaTypeDefinitionID second[F_VALUE_DEPTH_MAX];
  uint32                count;
} FormaTransformPairs;

static boolean f_transform_match(const FormaRuntime *first, FormaTypeDefinitionID first_type, const FormaRuntime *second,
                                 FormaTypeDefinitionID second_type, FormaTransformPairs *pairs) {
  const FormaRuntimeTypeDefinition *a;
  const FormaRuntimeTypeDefinition *b;
  boolean                           matched = TRUE;
  uint32                            i;
  uint32                            j;

  if (!f_transform_identities_match(first, first_type, second, second_type)) {
    return FALSE;
  }

  first_type  = forma_runtime_type_get(first, first_type)->base;
  second_type = forma_runtime_type_get(second, second_type)->base;
  a           = forma_runtime_type_get(first, first_type);
  b           = forma_runtime_type_get(second, second_type);

  if (a->representation != b->representation || a->size != b->size) {
    return FALSE;
  }

  for (i = 0U; i < pairs->count; i++) {
    if (pairs->first[i] == first_type && pairs->second[i] == second_type) {
      return TRUE;
    }
  }

  if (pairs->count == F_VALUE_DEPTH_MAX) {
    return FALSE;
  }

  pairs->first[pairs->count]  = first_type;
  pairs->second[pairs->count] = second_type;
  pairs->count++;

  switch (a->representation) {
  case FFR_ENUM:
    matched = (boolean)(a->info.t_enum.values_count == b->info.t_enum.values_count);
    for (i = 0U; matched && i < a->info.t_enum.values_count; i++) {
      matched = (boolean)(a->info.t_enum.values[i].value == b->info.t_enum.values[i].value &&
                          nexus_strings_string_equals(a->info.t_enum.values[i].name, b->info.t_enum.values[i].name));
    }
    break;
  case FFR_STRUCT:
  case FFR_UNION:
    j       = a->info.t_struct.ordered_fields_count;
    matched = (boolean)(j == b->info.t_struct.ordered_fields_count);
    for (i = 0U; matched && i < j; i++) {
      matched = (boolean)(a->info.t_struct.offsets[i] == b->info.t_struct.offsets[i] &&
                          nexus_strings_string_equals(a->info.t_struct.ordered_fields[i].name, b->info.t_struct.ordered_fields[i].name) &&
                          f_transform_match(first, a->info.t_struct.ordered_fields[i].type_definition_id, second,
                                            b->info.t_struct.ordered_fields[i].type_definition_id, pairs));
    }
    break;
  case FFR_ARRAY:
    matched = (boolean)(a->info.array.count == b->info.array.count &&
                        f_transform_match(first, a->info.array.element, second, b->info.array.element, pairs));
    break;
  case FFR_LIST:
    matched = f_transform_match(first, a->info.list.element, second, b->info.list.element, pairs);
    break;
  case FFR_REFERENCE:
    matched = f_transform_names_match(first, a->info.reference.target, second, b->info.reference.target);
    break;
  case FFR_OPAQUE:
    matched = (boolean)(a->alignment == b->alignment);
    break;
  default:
    break;
  }

  pairs->count--;

  return matched;
}

boolean forma_transform_types_match(const FormaRuntime *first, FormaTypeDefinitionID first_type, const FormaRuntime *second,
                                    FormaTypeDefinitionID second_type) {
  FormaTransformPairs pairs;

  pairs.count = 0U;

  return f_transform_match(first, first_type, second, second_type, &pairs);
}

/* ---------------------------------------------------------------------------- */
/* CONVERTING                                                                   */
/* ---------------------------------------------------------------------------- */

/* How one run of a struct's bytes, or one field, is filled from another version of the struct. */
typedef struct FormaTransformStep {
  uint32                source_offset;
  uint32                offset;
  uint32                size;     /* bytes that mean the same in both, or 0 to convert the field */
  boolean               releases; /* the field already holds a default text or list to give back */
  FormaTypeDefinitionID source_type;
  FormaTypeDefinitionID type;
} FormaTransformStep;

/* The steps between one pair of struct types, worked out once per copy rather than once per record. */
typedef struct FormaTransformPlan {
  FormaTransformStep   *steps;
  const FormaRuntime   *source_runtime; /* type IDs of two registries overlap */
  uint16                steps_count;
  FormaTypeDefinitionID source_type;
  FormaTypeDefinitionID type;
  boolean               drops; /* a source field has nowhere to go */
} FormaTransformPlan;

/*
Records on their way from one document into another, or, when source and destination are one, from
an older definition of their type to the program's. There texts and lists stay where they are.
*/
typedef struct FormaTransformCopy {
  const FormaHandle  *source;
  const FormaRuntime *source_runtime; /* describes the records being read */
  FormaHandle        *destination;
  NexusDataList      *plans; /* FormaTransformPlan */

  uint64    *claimed; /* one bit per heap unit: list blocks already followed; in place only */
  uint_large claimed_words;

  boolean data_loss;
} FormaTransformCopy;

static boolean f_transform_is_in_place(const FormaTransformCopy *copy) {
  return (boolean)(copy->source == copy->destination);
}

/* TRUE when a value's bytes mean the same in both and can be taken as they are. */
static boolean f_transform_bytes_are_same(const FormaTransformCopy *copy, FormaTypeDefinitionID from_type, FormaTypeDefinitionID to_type) {
  const FormaRuntime *runtime = copy->destination->runtime;

  /* Into another document, a text or list has to be copied with what it names. */
  return (
      boolean)((f_transform_is_in_place(copy) || !forma_runtime_type_get(runtime, forma_runtime_type_get(runtime, to_type)->base)->holds_storage) &&
               forma_transform_types_match(copy->source_runtime, from_type, runtime, to_type));
}

/* Returns by value: working out a plan for a nested struct may move the list. */
static FormaTransformPlan f_transform_plan_get(FormaTransformCopy *copy, FormaTypeDefinitionID source_type, FormaTypeDefinitionID type) {
  const FormaRuntimeTypeDefinition *from   = forma_runtime_type_get(copy->source_runtime, source_type);
  const FormaRuntimeTypeDefinition *target = forma_runtime_type_get(copy->destination->runtime, type);
  const FormaTransformPlan         *plans  = (const FormaTransformPlan *)nexus_data_list_data_get(copy->plans);
  FormaTransformPlan                plan;
  uint32                            fields        = from->info.t_struct.ordered_fields_count;
  uint32                            matched       = 0U;
  uint32                            previous_from = 0U;
  uint32                            previous      = 0U;
  uint32                            i;
  uint32                            j;

  for (i = 0U; i < nexus_data_list_length_get(copy->plans); i++) {
    if (plans[i].source_runtime == copy->source_runtime && plans[i].source_type == source_type && plans[i].type == type) {
      return plans[i];
    }
  }

  plan.source_runtime = copy->source_runtime;
  plan.source_type    = source_type;
  plan.type           = type;
  plan.steps_count    = 0U;
  plan.steps          = (FormaTransformStep *)nexus_memory_allocate((target->info.t_struct.ordered_fields_count + 1U) * NEXUS_SIZEOF(*plan.steps));

  for (i = 0U; i < target->info.t_struct.ordered_fields_count; i++) {
    /* Unchanged structs keep their field order, so the same position is tried first. */
    for (j = 0U; j < fields; j++) {
      uint32 at = (i + j) % fields;

      if (nexus_strings_string_equals(from->info.t_struct.ordered_fields[at].name, target->info.t_struct.ordered_fields[i].name)) {
        FormaTransformStep step;
        boolean            follows = (boolean)(plan.steps_count > 0U && at == previous_from + 1U && i == previous + 1U);

        step.source_offset = from->info.t_struct.offsets[at];
        step.offset        = target->info.t_struct.offsets[i];
        step.source_type   = from->info.t_struct.ordered_fields[at].type_definition_id;
        step.type          = target->info.t_struct.ordered_fields[i].type_definition_id;
        step.size =
            f_transform_bytes_are_same(copy, step.source_type, step.type) ? forma_runtime_type_get(copy->destination->runtime, step.type)->size : 0U;
        step.releases = (boolean)(step.size > 0U && forma_runtime_type_get(copy->destination->runtime,
                                                                           forma_runtime_type_get(copy->destination->runtime, step.type)->base)
                                                        ->holds_storage);
        matched++;

        /* Neighbours in both, the same distance apart, are one copy: only padding lies between. */
        if (follows && step.size > 0U && !step.releases && plan.steps[plan.steps_count - 1U].size > 0U &&
            !plan.steps[plan.steps_count - 1U].releases &&
            step.source_offset - plan.steps[plan.steps_count - 1U].source_offset == step.offset - plan.steps[plan.steps_count - 1U].offset) {
          plan.steps[plan.steps_count - 1U].size = step.offset + step.size - plan.steps[plan.steps_count - 1U].offset;
        } else {
          plan.steps[plan.steps_count++] = step;
        }

        previous_from = at;
        previous      = i;
        break;
      }
    }
  }

  plan.drops = (boolean)(matched < fields);
  nexus_data_list_append(copy->plans, &plan);

  return plan;
}

static boolean f_transform_is_number(FormaRepresentation representation) {
  return (boolean)(representation <= FFR_REAL64 || representation == FFR_ENUM);
}

/* Copies a number between two layouts; integers stay integers, so large ones keep every bit. */
static void f_transform_number_copy(const void *source, FormaField from, void *destination, FormaField into) {
  if (from.representation == FFR_REAL32 || from.representation == FFR_REAL64) {
    forma_field_real_set(destination, into, forma_field_real_get(source, from));
  } else if (from.representation <= FFR_UINT64 || from.representation == FFR_REFERENCE) {
    forma_field_uint_set(destination, into, forma_field_uint_get(source, from));
  } else {
    forma_field_int_set(destination, into, forma_field_int_get(source, from));
  }
}

/* Converts a number or enum, noting when the value cannot be carried exactly. */
static void f_transform_number_convert(FormaTransformCopy *copy, FormaTypeDefinitionID source_type, const byte *source_value,
                                       FormaTypeDefinitionID destination_type, byte *destination_value) {
  const FormaRuntimeTypeDefinition *from;
  const FormaRuntimeTypeDefinition *target;
  FormaField                        from_field = {0U, 0U, 0U};
  FormaField                        to_field   = {0U, 0U, 0U};
  uint32                            i;
  uint32                            j;

  from   = forma_runtime_type_get(copy->source_runtime, forma_runtime_type_get(copy->source_runtime, source_type)->base);
  target = forma_runtime_type_get(copy->destination->runtime, forma_runtime_type_get(copy->destination->runtime, destination_type)->base);

  from_field.representation = (uint16)from->representation;
  to_field.representation   = (uint16)target->representation;

  if (forma_runtime_type_get(copy->destination->runtime, destination_type)->is_boolean) {
    to_field.type_definition_id = FBTD_BOOLEAN;
  }

  if (target->representation == FFR_ENUM) {
    const char *name = NULL;
    real64      number;

    number = forma_field_real_get(source_value, from_field);

    for (i = 0U; from->representation == FFR_ENUM && i < from->info.t_enum.values_count; i++) {
      if ((real64)from->info.t_enum.values[i].value == number) {
        name = from->info.t_enum.values[i].name;
      }
    }

    /* Enum values keep their names across versions; plain numbers must be declared values. */
    for (j = 0U; j < target->info.t_enum.values_count; j++) {
      if (name != NULL ? nexus_strings_string_equals(target->info.t_enum.values[j].name, name)
                       : (real64)target->info.t_enum.values[j].value == number) {
        *(int32 *)(void *)destination_value = target->info.t_enum.values[j].value;

        return;
      }
    }

    copy->data_loss = TRUE;

    return;
  }

  if (from->representation <= FFR_INT64 && target->representation <= FFR_INT64) {
    boolean negative;
    uint64  magnitude;
    uint64  limit;
    uint64  minimum_magnitude;
    int64   signed_value = 0;
    uint64  value        = 0U;

    /* Integers are carried as integers: a double would round large ones. */
    switch (from->representation) {
    case FFR_UINT8:
      value = *source_value;
      break;
    case FFR_UINT16:
      value = *(const uint16 *)(const void *)source_value;
      break;
    case FFR_UINT32:
      value = *(const uint32 *)(const void *)source_value;
      break;
    case FFR_UINT64:
      value = *(const uint64 *)(const void *)source_value;
      break;
    case FFR_INT8:
      signed_value = (int64) * (const int8 *)source_value;
      break;
    case FFR_INT16:
      signed_value = *(const int16 *)(const void *)source_value;
      break;
    case FFR_INT32:
      signed_value = *(const int32 *)(const void *)source_value;
      break;
    default:
      signed_value = *(const int64 *)(const void *)source_value;
      break;
    }

    negative  = (boolean)(from->representation >= FFR_INT8 && signed_value < 0);
    magnitude = value;

    if (from->representation >= FFR_INT8) {
      magnitude = negative ? 0U - (uint64)signed_value : (uint64)signed_value;
    }

    if (target->representation <= FFR_UINT64) {
      limit             = target->size == 8U ? UINT64_MAX_VAL : ((uint64)1U << (target->size * 8U)) - 1U;
      minimum_magnitude = 0U;
    } else {
      limit             = ((uint64)1U << (target->size * 8U - 1U)) - 1U;
      minimum_magnitude = limit + 1U;
    }

    if (forma_runtime_type_get(copy->destination->runtime, destination_type)->is_boolean) {
      limit = 1U;
    }

    if (magnitude > (negative ? minimum_magnitude : limit)) {
      copy->data_loss = TRUE;
      magnitude       = negative ? minimum_magnitude : limit;
    }

    value = negative ? 0U - magnitude : magnitude;

    if (target->size == 1U) {
      *destination_value = (byte)value;
    } else if (target->size == 2U) {
      *(uint16 *)(void *)destination_value = (uint16)value;
    } else if (target->size == 4U) {
      *(uint32 *)(void *)destination_value = (uint32)value;
    } else {
      *(uint64 *)(void *)destination_value = value;
    }

    return;
  }

  {
    real64 number = forma_field_real_get(source_value, from_field);

    forma_field_real_set(destination_value, to_field, number);

    /* NaN is carried by the reals and compares unequal to itself. */
    if (forma_field_real_get(destination_value, to_field) != number && number == number) {
      copy->data_loss = TRUE;
    }

    /* A large integer is already rounded as a real64 above, so its own bits say whether a real holds it. */
    if (from->representation <= FFR_INT64 && (target->representation == FFR_REAL32 || target->representation == FFR_REAL64)) {
      uint64 magnitude = forma_field_uint_get(source_value, from_field);
      uint32 mantissa  = target->representation == FFR_REAL32 ? 24U : 53U;

      if (from->representation >= FFR_INT8) {
        int64 integer = forma_field_int_get(source_value, from_field);

        magnitude = integer < 0 ? 0U - (uint64)integer : (uint64)integer;
      }

      if (magnitude != 0U && (magnitude >> nexus_bits_uint64_trailing_zeros(magnitude)) >= ((uint64)1U << mantissa)) {
        copy->data_loss = TRUE;
      }
    }
  }
}

static NexusError *f_transform_value_convert(FormaTransformCopy *copy, FormaTypeDefinitionID source_type, const byte *source_value,
                                             FormaTypeDefinitionID destination_type, byte *destination_value, uint32 depth);

/* Fills one struct from another version of it, as its plan says. */
static NexusError *f_transform_plan_apply(FormaTransformCopy *copy, const FormaTransformPlan *plan, const byte *source_value, byte *destination_value,
                                          uint32 depth) {
  NexusError *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  uint32      i;

  for (i = 0U; i < plan->steps_count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    const FormaTransformStep *step = plan->steps + i;

    if (step->size > 0U) {
      if (step->releases) {
        forma_storage_value_release(copy->destination, step->type, destination_value + step->offset);
      }

      nexus_memory_bytes_move(source_value + step->source_offset, destination_value + step->offset, step->size);
    } else {
      error =
          f_transform_value_convert(copy, step->source_type, source_value + step->source_offset, step->type, destination_value + step->offset, depth);
    }
  }

  if (plan->drops) {
    copy->data_loss = TRUE;
  }

  return error;
}

/* Marks a source block as followed; FALSE when it already was, which no sound document shows. */
static boolean f_transform_block_claim(FormaTransformCopy *copy, uint64 block) {
  uint64 bit = (uint64)1U << (block % 64U);

  if (block / 64U >= copy->claimed_words || (copy->claimed[block / 64U] & bit) != 0U) {
    return FALSE;
  }

  copy->claimed[block / 64U] |= bit;

  return TRUE;
}

/* Makes a new list of the source's elements, each converted into a default of the destination's element. */
static NexusError *f_transform_list_convert(FormaTransformCopy *copy, const FormaRuntimeTypeDefinition *from, FormaList from_list,
                                            const FormaRuntimeTypeDefinition *target, FormaTypeDefinitionID destination_type, FormaList *to_list,
                                            uint32 depth) {
  FormaHandle                      *destination  = copy->destination;
  FormaTypeDefinitionID             from_element = from->info.list.element;
  FormaTypeDefinitionID             to_element   = target->info.list.element;
  const FormaRuntimeTypeDefinition *element;
  const byte                       *from_data;
  byte                             *to_data;
  NexusError                       *error;
  uint64                            capacity;
  uint64                            block;
  uint32                            from_size;
  uint32                            i;
  boolean                           defaults;

  forma_storage_value_release(destination, destination_type, (byte *)to_list);

  if (from_list.count == 0U) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  element   = forma_runtime_type_get(destination->runtime, to_element);
  from_size = forma_runtime_type_get(copy->source_runtime, from_element)->size;
  from_data = forma_storage_block_get(copy->source, from_list._block, &capacity);

  if (from_data == NULL || from_list.count > capacity / from_size ||
      (f_transform_is_in_place(copy) && !f_transform_block_claim(copy, from_list._block))) {
    copy->data_loss = TRUE;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  error = forma_storage_block_allocate(destination, (uint64)from_list.count * element->size, &block, &to_data);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  to_list->_block = block;
  to_list->count  = from_list.count;

  if (f_transform_bytes_are_same(copy, from_element, to_element)) {
    nexus_memory_bytes_move(from_data, to_data, (uint_large)from_list.count * element->size);

    return error;
  }

  defaults = (boolean)(element->template_bytes != NULL || element->text_defaults_count > 0U);

  for (i = 0U; i < from_list.count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    byte *target_value = to_data + ((uint_large)i * element->size);

    if (defaults) {
      error = forma_storage_value_initialize(destination, to_element, target_value);
    }

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = f_transform_value_convert(copy, from_element, from_data + ((uint_large)i * from_size), to_element, target_value, depth + 1U);
    }
  }

  return error;
}

static NexusError *f_transform_value_convert(FormaTransformCopy *copy, FormaTypeDefinitionID source_type, const byte *source_value,
                                             FormaTypeDefinitionID destination_type, byte *destination_value, uint32 depth) {
  const FormaRuntime               *source_runtime      = copy->source_runtime;
  const FormaRuntime               *destination_runtime = copy->destination->runtime;
  const FormaRuntimeTypeDefinition *from;
  const FormaRuntimeTypeDefinition *target;
  NexusError                       *error     = NEXUS_PROGRAM_ERROR_SUCCESS();
  FormaTypeDefinitionID             from_base = forma_runtime_type_get(source_runtime, source_type)->base;
  FormaTypeDefinitionID             to_base   = forma_runtime_type_get(destination_runtime, destination_type)->base;
  uint32                            i;

  from   = forma_runtime_type_get(source_runtime, from_base);
  target = forma_runtime_type_get(destination_runtime, to_base);

  if (from->representation == FFR_OPAQUE && target->representation == FFR_OPAQUE &&
      f_transform_names_match(source_runtime, from_base, destination_runtime, to_base)) {
    if (from->size != target->size || from->alignment != target->alignment) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_DATA_LOSS, "the opaque type '%s' changed size, which only its owner can convert",
                                         target->definition_name);
    }

    nexus_memory_bytes_move(source_value, destination_value, target->size);

    return error;
  }

  /* An opaque type's number hooks are its owner's consent to convert it. */
  if (from->representation == FFR_OPAQUE && from->info.opaque.to_number != NULL && f_transform_is_number(target->representation)) {
    real64     number = from->info.opaque.to_number(source_value, from->info.opaque.user_data);
    FormaField field  = {0U, 0U, 0U};

    field.representation = (uint16)target->representation;
    forma_field_real_set(destination_value, field, number);

    return error;
  }

  if (target->representation == FFR_OPAQUE && target->info.opaque.from_number != NULL && f_transform_is_number(from->representation)) {
    FormaField field = {0U, 0U, 0U};

    field.representation = (uint16)from->representation;
    target->info.opaque.from_number(destination_value, forma_field_real_get(source_value, field), target->info.opaque.user_data);

    return error;
  }

  if (!f_transform_identities_match(source_runtime, source_type, destination_runtime, destination_type)) {
    copy->data_loss = TRUE;

    return error;
  }

  if (f_transform_is_number(from->representation) && f_transform_is_number(target->representation)) {
    f_transform_number_convert(copy, source_type, source_value, destination_type, destination_value);

    return error;
  }

  if (from->representation != target->representation || depth >= F_LIST_DEPTH_MAX) {
    copy->data_loss = TRUE;

    return error;
  }

  switch (target->representation) {
  case FFR_TEXT: {
    const char *text;

    if (f_transform_is_in_place(copy)) {
      forma_storage_value_release(copy->destination, destination_type, destination_value);
      nexus_memory_bytes_move(source_value, destination_value, NEXUS_SIZEOF(FormaText));

      return error;
    }

    text = forma_string_get(copy->source, *(const FormaText *)(const void *)source_value);

    if (text == NULL) {
      copy->data_loss = TRUE;

      return error;
    }

    return forma_string_set(copy->destination, (FormaText *)(void *)destination_value, text);
  }
  case FFR_STRUCT: {
    FormaTransformPlan plan = f_transform_plan_get(copy, from_base, to_base);

    return f_transform_plan_apply(copy, &plan, source_value, destination_value, depth);
  }
  case FFR_UNION: {
    uint32 variant = *(const uint32 *)(const void *)source_value;

    for (i = 0U; variant < from->info.t_struct.ordered_fields_count && i < target->info.t_struct.ordered_fields_count; i++) {
      FormaTypeDefinitionID chosen  = target->info.t_struct.ordered_fields[i].type_definition_id;
      byte                 *payload = destination_value + target->info.t_struct.offsets[i];

      if (!nexus_strings_string_equals(from->info.t_struct.ordered_fields[variant].name, target->info.t_struct.ordered_fields[i].name)) {
        continue;
      }

      forma_storage_value_release(copy->destination, destination_type, destination_value);
      nexus_memory_bytes_clear(destination_value, target->size);
      *(uint32 *)(void *)destination_value = i;

      error = forma_storage_value_initialize(copy->destination, chosen, payload);

      return error->code != GLOBAL_NEXUS_ERROR_SUCCESS
                 ? error
                 : f_transform_value_convert(copy, from->info.t_struct.ordered_fields[variant].type_definition_id,
                                             source_value + from->info.t_struct.offsets[variant], chosen, payload, depth);
    }

    copy->data_loss = TRUE;

    return error;
  }
  case FFR_ARRAY: {
    FormaTypeDefinitionID from_element = from->info.array.element;
    FormaTypeDefinitionID to_element   = target->info.array.element;
    uint32                from_size    = forma_runtime_type_get(source_runtime, from_element)->size;
    uint32                to_size      = forma_runtime_type_get(destination_runtime, to_element)->size;
    uint32                count        = from->info.array.count < target->info.array.count ? from->info.array.count : target->info.array.count;

    for (i = 0U; i < count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
      error = f_transform_value_convert(copy, from_element, source_value + ((uint_large)i * from_size), to_element,
                                        destination_value + ((uint_large)i * to_size), depth);
    }

    if (from->info.array.count > target->info.array.count) {
      copy->data_loss = TRUE;
    }

    return error;
  }
  case FFR_LIST: {
    /* Read once: in a damaged document, new room can lie over the list being read. */
    FormaList  from_list = *(const FormaList *)(const void *)source_value;
    FormaList *to_list   = (FormaList *)(void *)destination_value;

    /* Unchanged elements stay in their block, whatever they hold. */
    if (f_transform_is_in_place(copy) && f_transform_bytes_are_same(copy, from->info.list.element, target->info.list.element)) {
      forma_storage_value_release(copy->destination, destination_type, destination_value);
      *to_list = from_list;

      return error;
    }

    return f_transform_list_convert(copy, from, from_list, target, destination_type, to_list, depth);
  }
  case FFR_REFERENCE: {
    uint64 reference = from->size == 8U ? *(const uint64 *)(const void *)source_value : *(const uint32 *)(const void *)source_value;

    if (!f_transform_names_match(source_runtime, from->info.reference.target, destination_runtime, target->info.reference.target) ||
        (target->size == 4U && reference > UINT32_MAX_VAL)) {
      copy->data_loss = TRUE;
    } else if (target->size == 8U) {
      *(uint64 *)(void *)destination_value = reference;
    } else {
      *(uint32 *)(void *)destination_value = (uint32)reference;
    }

    return error;
  }
  default:
    copy->data_loss = TRUE;

    return error;
  }
}

/* Fills an empty table, its segments reserved, with every record of another, each at its index. */
static NexusError *f_transform_records_convert(FormaTransformCopy *copy, const FormaTable *source_table, FormaTypeDefinitionID source_type,
                                               FormaTable *table) {
  FormaHandle                      *destination = copy->destination;
  const FormaRuntimeTypeDefinition *definition;
  FormaTransformPlan                plan;
  NexusError                       *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  boolean                           defaults;
  FormaRecordIndex                  slot;
  uint32                            i;

  table->slot_count = source_table->slot_count;

  /* An unchanged table without texts or lists is taken segment by segment: its records, then their live bits. */
  if (table->shift == source_table->shift && table->stride == source_table->stride && f_transform_bytes_are_same(copy, source_type, table->type)) {
    for (i = 0U; i < table->segments_count && i < source_table->segments_count; i++) {
      uint64 first = (((uint64)1U << i) - 1U) << table->shift;
      uint64 used  = (uint64)1U << (table->shift + i);

      /* Slots past the last one are zero already; leaving them alone keeps their pages unused. */
      used = used < source_table->slot_count - first ? used : source_table->slot_count - first;

      nexus_memory_bytes_copy(source_table->segments[i], table->segments[i], (uint_large)used * table->stride);
      nexus_memory_bytes_copy(forma_storage_table_live_bits(source_table, i), forma_storage_table_live_bits(table, i),
                              (uint_large)((used + 63U) / 64U) * NEXUS_SIZEOF(uint64));
    }

    table->record_count = source_table->record_count;
  } else {
    definition = forma_runtime_type_get(destination->runtime, table->type);
    /* New segments are zero, so records without defaults need no initializing. */
    defaults = (boolean)(definition->template_bytes != NULL || definition->text_defaults_count > 0U);
    plan     = f_transform_plan_get(copy, forma_runtime_type_get(copy->source_runtime, source_type)->base, table->type);

    for (slot = 0U; slot < source_table->slot_count && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; slot++) {
      const byte      *from;
      byte            *target;
      uint32           segment;
      FormaRecordIndex local;

      from = forma_storage_table_slot(source_table, slot, &segment, &local);

      if ((forma_storage_table_live_bits(source_table, segment)[local / 64U] & ((uint64)1U << (local % 64U))) == 0U) {
        continue;
      }

      target = forma_storage_table_slot(table, slot, &segment, &local);
      forma_storage_table_live_bits(table, segment)[local / 64U] |= (uint64)1U << (local % 64U);
      table->record_count++;

      if (defaults) {
        error = forma_storage_value_initialize(destination, table->type, target);
      }

      if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        error = f_transform_plan_apply(copy, &plan, from, target, 0U);
      }
    }
  }

  /* Written straight into the segments, so their pages are marked here. */
  for (i = 0U; i < table->segments_count && i < source_table->segments_count; i++) {
    forma_storage_dirty_mark(destination, table->segment_offsets[i], forma_storage_table_segment_size_get(table, i));
  }

  return error;
}

/* Copies one table into another document, keeping every record at its index so links stay true. */
static NexusError *f_transform_table_copy(FormaTransformCopy *copy, const FormaTable *source_table, FormaTypeDefinitionID source_type) {
  FormaHandle          *destination = copy->destination;
  FormaTable           *table;
  FormaTypeDefinitionID type;
  NexusError           *error;

  error = forma_schema_types_adopt(destination->runtime, copy->source_runtime, source_type, &type);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = forma_storage_table_ensure(destination, type, &table);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    /* The program now uses the name for something that cannot hold records. */
    if (error->code == GLOBAL_FORMA_TYPE_DEFINITION_INVALID || error->code == GLOBAL_FORMA_TYPE_DEFINITION_INCOMPLETE) {
      copy->data_loss = (boolean)(copy->data_loss || source_table->record_count > 0U);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    return error;
  }

  /* Two of the document's types that are one to the program now: the second has nowhere to go. */
  if (table->slot_count != 0U) {
    copy->data_loss = (boolean)(copy->data_loss || source_table->record_count > 0U);

    return error;
  }

  error = forma_storage_table_reserve(destination, table, source_table->slot_count);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  return f_transform_records_convert(copy, source_table, source_type, table);
}

static void f_transform_copy_initialize(FormaTransformCopy *copy, const FormaHandle *source, FormaHandle *destination) {
  copy->source         = source;
  copy->source_runtime = source->runtime;
  copy->destination    = destination;
  copy->plans          = nexus_data_list_create(NEXUS_SIZEOF(FormaTransformPlan), 4U);
  copy->claimed        = NULL;
  copy->claimed_words  = 0U;
  copy->data_loss      = FALSE;
}

static void f_transform_copy_release(FormaTransformCopy *copy) {
  uint_large i;

  for (i = 0U; i < nexus_data_list_length_get(copy->plans); i++) {
    nexus_memory_deallocate(((const FormaTransformPlan *)nexus_data_list_data_get(copy->plans))[i].steps);
  }

  nexus_data_list_destroy(copy->plans);

  if (copy->claimed != NULL) {
    forma_storage_bits_destroy(copy->claimed, copy->claimed_words);
  }
}

NexusError *forma_transform_document_copy(const FormaHandle *source, FormaHandle *destination, boolean *out_data_loss) {
  FormaTransformCopy copy;
  NexusError        *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  uint32             i;

  f_transform_copy_initialize(&copy, source, destination);

  for (i = 0U; i < source->tables_capacity && error->code == GLOBAL_NEXUS_ERROR_SUCCESS; i++) {
    if (source->tables[i] != NULL) {
      copy.source_runtime = source->runtime;
      error               = f_transform_table_copy(&copy, source->tables[i], source->tables[i]->type);
    } else if (source->stored_tables != NULL && source->stored_tables[i] != NULL) {
      /* Not converted yet: it goes straight from the document's definition into the destination. */
      copy.source_runtime = source->stored_runtime;
      error               = f_transform_table_copy(&copy, source->stored_tables[i], source->stored_tables[i]->stored_type);
    }
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && source->has_root) {
    FormaTypeDefinitionID type;

    error = forma_schema_types_adopt(destination->runtime, source->runtime, source->root_type, &type);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && forma_table_record_is_live(destination, type, source->root_index)) {
      destination->root_type  = forma_runtime_type_get(destination->runtime, type)->base;
      destination->root_index = source->root_index;
      destination->has_root   = TRUE;
    }
  }

  *out_data_loss = copy.data_loss;
  f_transform_copy_release(&copy);

  return error;
}

NexusError *forma_transform_table_convert(FormaHandle *handle, const FormaTable *stored, FormaTable **out_table, boolean *out_data_loss) {
  FormaTransformCopy copy;
  FormaTable        *table;
  NexusError        *error;

  f_transform_copy_initialize(&copy, handle, handle);
  copy.source_runtime = handle->stored_runtime;
  copy.claimed_words  = (uint_large)((handle->image_size / F_HEAP_UNIT / 64U) + 1U);
  copy.claimed        = forma_storage_bits_create(copy.claimed_words);
  table               = forma_storage_table_create(handle, stored->type);

  error = forma_storage_table_reserve(handle, table, stored->slot_count);
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = f_transform_records_convert(&copy, stored, stored->stored_type, table);
  }

  *out_table     = NULL;
  *out_data_loss = copy.data_loss;

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    *out_table = table;
  } else {
    forma_storage_table_discard(handle, table);
  }

  f_transform_copy_release(&copy);

  return error;
}

/* ---------------------------------------------------------------------------- */
/* CLIENT STRUCTS                                                               */
/* ---------------------------------------------------------------------------- */

typedef enum FormaTransformOperationKind {
  FTOK_COPY,
  FTOK_NUMBER,
  FTOK_TEXT
} FormaTransformOperationKind;

typedef struct FormaTransformOperation {
  FormaTransformOperationKind kind;

  uint32     size;
  FormaField record; /* in the document */
  FormaField member; /* in the client struct */
} FormaTransformOperation;

struct FormaTransform {
  FormaRuntime         *runtime;
  FormaTypeDefinitionID type;
  uint32                struct_size;
  uint32                operations_count;

  FormaTransformOperation operations[1]; /* operations_count of them */
};

/* Bytes of a number of this representation in a client struct; zero for others. */
static uint32 f_transform_number_size_get(FormaRepresentation representation) {
  static const uint32 sizes[] = {1U, 2U, 4U, 8U, 1U, 2U, 4U, 8U, 4U, 8U};

  if (representation <= FFR_REAL64) {
    return sizes[representation];
  }

  if (representation == FFR_REFERENCE) {
    return (uint32)NEXUS_SIZEOF(FormaReference);
  }

  return representation == FFR_ENUM ? 4U : 0U;
}

NexusError *forma_transform_create(FormaRuntime *runtime, FormaTypeDefinitionID type, const FormaBinding *bindings, uint16 bindings_count,
                                   uint32 struct_size, FormaTransform **out_transform) {
  const FormaRuntimeTypeDefinition *definition;
  FormaTransform                   *transform;
  NexusError                       *error;
  uint32                            i;
  uint32                            j;
  uint32                            written;

  NEXUS_PROGRAM_PRECONDITION(runtime != NULL, "runtime must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(bindings != NULL, "bindings must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(bindings_count > 0U, "bindings_count must be greater than zero");
  NEXUS_PROGRAM_PRECONDITION(struct_size > 0U, "struct_size must be greater than zero");
  NEXUS_PROGRAM_PRECONDITION(out_transform != NULL, "out_transform must not be NULL");

  *out_transform = NULL;

  if (type >= nexus_data_slabbed_list_length_get(runtime->type_definitions) ||
      forma_runtime_type_get(runtime, forma_runtime_type_get(runtime, type)->base)->definition_kind != FTDK_STRUCT) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "a transform needs a struct type");
  }

  transform =
      (FormaTransform *)nexus_memory_allocate(NEXUS_SIZEOF(*transform) + ((uint_large)(bindings_count - 1U) * NEXUS_SIZEOF(FormaTransformOperation)));
  transform->runtime     = runtime;
  transform->type        = forma_runtime_type_get(runtime, type)->base;
  transform->struct_size = struct_size;

  error = NEXUS_PROGRAM_ERROR_SUCCESS();

  for (i = 0U; i < bindings_count; i++) {
    FormaTransformOperation *operation = transform->operations + i;
    FormaRepresentation      field;
    FormaRepresentation      member = bindings[i].representation;
    uint32                   member_size;

    NEXUS_PROGRAM_PRECONDITION(bindings[i].field_name != NULL, "field_name must not be NULL");

    error = forma_field_resolve(runtime, transform->type, bindings[i].field_name, &operation->record);
    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      break;
    }

    field                                = (FormaRepresentation)operation->record.representation;
    definition                           = forma_runtime_type_get(runtime, operation->record.type_definition_id);
    member_size                          = f_transform_number_size_get(member);
    operation->member.offset             = bindings[i].offset;
    operation->member.representation     = (uint16)member;
    operation->member.type_definition_id = FBTD_COUNT;
    operation->size                      = definition->size;

    if (member_size != 0U && f_transform_number_size_get(field) != 0U) {
      /* The same bytes mean the same number; booleans are normalized like any conversion. */
      boolean same = (boolean)(member_size == definition->size && !definition->is_boolean &&
                               (member == field || (field == FFR_ENUM && member == FFR_INT32) ||
                                (field == FFR_REFERENCE && member == (NEXUS_SIZEOF(FormaReference) == 8U ? FFR_UINT64 : FFR_UINT32))));

      operation->kind = same ? FTOK_COPY : FTOK_NUMBER;
    } else if (field == FFR_TEXT && member == FFR_TEXT) {
      operation->kind = FTOK_TEXT;
      member_size     = (uint32)NEXUS_SIZEOF(const char *);
    } else if (field == member && (field == FFR_STRUCT || field == FFR_ARRAY || field == FFR_OPAQUE) && !definition->holds_storage) {
      operation->kind = FTOK_COPY;
      member_size     = definition->size;
    } else {
      error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "the member bound to '%s' cannot hold it", bindings[i].field_name);
      break;
    }

    if (bindings[i].offset > struct_size || member_size > struct_size - bindings[i].offset) {
      error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_TYPE_DEFINITION_INVALID, "the member bound to '%s' leaves the struct", bindings[i].field_name);
      break;
    }
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    nexus_memory_deallocate(transform);

    return error;
  }

  /* In record order, neighbouring copies become one. */
  for (i = 1U; i < bindings_count; i++) {
    FormaTransformOperation held = transform->operations[i];

    for (j = i; j > 0U && transform->operations[j - 1U].record.offset > held.record.offset; j--) {
      transform->operations[j] = transform->operations[j - 1U];
    }

    transform->operations[j] = held;
  }

  written = 0U;

  for (i = 1U; i < bindings_count; i++) {
    FormaTransformOperation *last = transform->operations + written;
    FormaTransformOperation *next = transform->operations + i;

    if (last->kind == FTOK_COPY && next->kind == FTOK_COPY && last->record.offset + last->size == next->record.offset &&
        last->member.offset + last->size == next->member.offset) {
      last->size += next->size;
    } else {
      transform->operations[++written] = *next;
    }
  }

  transform->operations_count = written + 1U;
  *out_transform              = transform;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

void forma_transform_destroy(FormaTransform *transform) {
  if (transform != NULL) {
    nexus_memory_deallocate(transform);
  }
}

NexusError *forma_transform_records_import(const FormaTransform *transform, FormaHandle *handle, const void *structs, FormaRecordIndex count,
                                           FormaRecordIndex *out_first_index) {
  const byte      *source = (const byte *)structs;
  FormaTable      *table;
  NexusError      *error;
  FormaRecordIndex first;
  FormaRecordIndex i;
  uint32           j;

  NEXUS_PROGRAM_PRECONDITION(transform != NULL, "transform must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(structs != NULL, "structs must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_first_index != NULL, "out_first_index must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(handle->runtime == transform->runtime, "transform and handle must share a runtime");

  error = forma_table_slots_append(handle, transform->type, count, &first);
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  *out_first_index = first;
  table            = forma_storage_table_find(handle, transform->type);

  for (i = 0U; i < count; i++) {
    const byte      *member = source + ((uint_large)i * transform->struct_size);
    byte            *record;
    uint32           segment;
    FormaRecordIndex local;

    record = forma_storage_table_slot(table, first + i, &segment, &local);

    for (j = 0U; j < transform->operations_count; j++) {
      const FormaTransformOperation *operation = transform->operations + j;

      if (operation->kind == FTOK_COPY) {
        nexus_memory_bytes_copy(member + operation->member.offset, record + operation->record.offset, operation->size);
      } else if (operation->kind == FTOK_NUMBER) {
        f_transform_number_copy(member, operation->member, record, operation->record);
      } else {
        const char *text;

        nexus_memory_bytes_copy(member + operation->member.offset, (void *)&text, NEXUS_SIZEOF(text));
        error = forma_string_set(handle, (FormaText *)(void *)(record + operation->record.offset), text == NULL ? "" : text);
        if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
          return error;
        }
      }
    }
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *forma_transform_records_export(const FormaTransform *transform, const FormaHandle *handle, FormaRecordIndex first_index,
                                           FormaRecordIndex count, void *out_structs) {
  byte            *target = (byte *)out_structs;
  FormaRecordIndex i;
  uint32           j;

  NEXUS_PROGRAM_PRECONDITION(transform != NULL, "transform must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(handle != NULL, "handle must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(out_structs != NULL, "out_structs must not be NULL");
  NEXUS_PROGRAM_PRECONDITION(handle->runtime == transform->runtime, "transform and handle must share a runtime");

  for (i = 0U; i < count; i++) {
    byte       *member = target + ((uint_large)i * transform->struct_size);
    const byte *record = (const byte *)forma_table_record_get(handle, transform->type, first_index + i);

    if (record == NULL) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_FORMA_HANDLE_RECORD_NOT_FOUND, "there is no record %llu", (unsigned long long)(first_index + i));
    }

    for (j = 0U; j < transform->operations_count; j++) {
      const FormaTransformOperation *operation = transform->operations + j;

      if (operation->kind == FTOK_COPY) {
        nexus_memory_bytes_copy(record + operation->record.offset, member + operation->member.offset, operation->size);
      } else if (operation->kind == FTOK_NUMBER) {
        f_transform_number_copy(record, operation->record, member, operation->member);
      } else {
        const char *text = forma_string_get(handle, *(const FormaText *)(const void *)(record + operation->record.offset));

        nexus_memory_bytes_copy((const void *)&text, member + operation->member.offset, NEXUS_SIZEOF(text));
      }
    }
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

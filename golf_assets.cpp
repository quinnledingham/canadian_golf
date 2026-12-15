//
// Loading meshes and pictures at boot. The asset packer will replace this.
//

struct Vertex {
  Vector3 position;
  Vector3 normal;
  Vector2 uv;
};

struct Mesh {
  u32 first_vertex;
  u32 vertex_count;
};

struct Vertex_List {
  Vertex *vertices;
  u32 count;
  u32 capacity;
};

#define OBJ_MAX_ELEMENTS 1024

internal void
asset_path(char *out, u32 size, const char *name) {
  // golf.exe runs from build/, next to assets/
  SDL_snprintf(out, size, "%s../assets/%s", SDL_GetBasePath(), name);
}

internal void
vertex_push(Vertex_List *list, Vertex vertex) {
  ASSERT(list->count < list->capacity);
  list->vertices[list->count++] = vertex;
}

internal float32
obj_number(const char **at) {
  char *end;
  float32 value = (float32)SDL_strtod(*at, &end);
  *at = end;
  return value;
}

// reads the triangles of a Wavefront OBJ file onto the end of the list
internal bool8
load_obj(Arena *scratch, const char *name, Vertex_List *list, Mesh *mesh) {
  char path[1024];
  asset_path(path, sizeof(path), name);

  char *text = (char *)SDL_LoadFile(path, NULL);
  if (!text) {
    app_log_error("load_obj(): %s\n", SDL_GetError());
    return false;
  }

  Arena_Temp temp = arena_temp_begin(scratch);
  Vector3 *positions = ARENA_PUSH_ARRAY(scratch, Vector3, OBJ_MAX_ELEMENTS);
  Vector3 *normals = ARENA_PUSH_ARRAY(scratch, Vector3, OBJ_MAX_ELEMENTS);
  Vector2 *uvs = ARENA_PUSH_ARRAY(scratch, Vector2, OBJ_MAX_ELEMENTS);
  u32 position_count = 0, normal_count = 0, uv_count = 0;

  mesh->first_vertex = list->count;
  bool8 ok = true;

  for (const char *line = text; line && *line && ok;) {
    const char *at = line + 2;

    if (line[0] == 'v' && line[1] == ' ') {
      ok = position_count < OBJ_MAX_ELEMENTS;
      if (ok) {
        Vector3 *p = &positions[position_count++];
        p->x = obj_number(&at);
        p->y = obj_number(&at);
        p->z = obj_number(&at);
      }
    } else if (line[0] == 'v' && line[1] == 'n') {
      ok = normal_count < OBJ_MAX_ELEMENTS;
      if (ok) {
        Vector3 *n = &normals[normal_count++];
        n->x = obj_number(&at);
        n->y = obj_number(&at);
        n->z = obj_number(&at);
      }
    } else if (line[0] == 'v' && line[1] == 't') {
      ok = uv_count < OBJ_MAX_ELEMENTS;
      if (ok) {
        Vector2 *uv = &uvs[uv_count++];
        uv->x = obj_number(&at);
        uv->y = 1.0f - obj_number(&at); // OBJ counts V from the bottom
      }
    } else if (line[0] == 'f' && line[1] == ' ') {
      // v, v/vt, v//vn or v/vt/vn, three times
      for (u32 corner = 0; corner < 3 && ok; corner++) {
        u32 index[3] = {};
        while (*at == ' ')
          at++;
        for (u32 part = 0; part < 3; part++) {
          while (*at >= '0' && *at <= '9') {
            index[part] = index[part] * 10 + (u32)(*at++ - '0');
          }
          if (*at != '/')
            break;
          at++;
        }

        ok = index[0] >= 1 && index[0] <= position_count && index[1] <= uv_count && index[2] <= normal_count;
        if (ok) {
          Vertex vertex = {};
          vertex.position = positions[index[0] - 1];
          if (index[1]) vertex.uv = uvs[index[1] - 1];
          if (index[2]) vertex.normal = normals[index[2] - 1];
          vertex_push(list, vertex);
        }
      }
    }

    line = SDL_strchr(line, '\n');
    if (line)
      line++;
  }

  mesh->vertex_count = list->count - mesh->first_vertex;
  arena_temp_end(temp);
  SDL_free(text);

  if (!ok || mesh->vertex_count == 0) {
    app_log_error("load_obj(): could not read %s\n", name);
    return false;
  }
  return true;
}

// RGBA pixels, to be freed with SDL_DestroySurface()
internal SDL_Surface*
load_image(const char *name) {
  char path[1024];
  asset_path(path, sizeof(path), name);

  SDL_Surface *loaded = SDL_LoadPNG(path);
  SDL_Surface *surface = loaded ? SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32) : NULL;
  SDL_DestroySurface(loaded);
  if (!surface)
    app_log_error("load_image(): %s: %s\n", name, SDL_GetError());
  return surface;
}

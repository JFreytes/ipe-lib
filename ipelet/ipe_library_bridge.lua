label = "Ipe library drop bridge"
about = [[
Experimental bridge for the Ipe Library Windows companion app.
Drag a library item onto the Ipe canvas, or copy it in the library and press
Ctrl+V in Ipe, then click to place it.
]]

local local_app_data = _G.os.getenv("LOCALAPPDATA")
local function normalize(path)
  return path:gsub("/", "\\"):gsub("\\+$", ""):lower()
end
local drop_root = local_app_data and normalize(local_app_data .. "\\IpeLibrary\\Drops")

local function packet_path(path)
  if not drop_root then return false end
  local normalized = normalize(path)
  local prefix = drop_root .. "\\figure-"
  if normalized:sub(1, #prefix) ~= prefix then return false end
  local suffix = normalized:sub(#prefix + 1)
  return #suffix == 36 and suffix:match("^[0-9a-f]+%.png$") ~= nil
end

local function read_packet(path)
  local metadata = path:sub(1, -5) .. ".txt"
  local file, err = ipe.openFile(metadata, "rb")
  if not file then return nil, "Cannot read drop metadata: " .. tostring(err) end
  local data = file:read(16385)
  file:close()
  if not data or #data > 16384 then return nil, "Drop metadata is missing or too large." end
  local source, number, scale, mode =
    data:match("^ipe%-library%-drop%-v3\n([^\r\n]+)\n(%d+)\n(%d+)\n([%a%-]+)\n$")
  if source then
    scale = tonumber(scale)
    if mode ~= "manual" and mode ~= "fit-reference" then
      return nil, "Drop metadata is invalid."
    end
  else
    source, number, scale =
      data:match("^ipe%-library%-drop%-v2\n([^\r\n]+)\n(%d+)\n(%d+)\n$")
    if source then
      scale = tonumber(scale)
      mode = "manual"
    else
      source, number = data:match("^ipe%-library%-drop%-v1\n([^\r\n]+)\n(%d+)\n$")
      scale = 100
      mode = "manual"
    end
  end
  local page = tonumber(number)
  if not source or not page or page < 1 or page > 99999 or
     not scale or scale < 1 or scale > 1000 then
    return nil, "Drop metadata is invalid."
  end
  local absolute = source:match("^%a:[\\/]") or source:match("^\\\\")
  local extension = source:lower():match("%.([^%.\\/]+)$")
  if not absolute or (extension ~= "ipe" and extension ~= "pdf" and extension ~= "xml") then
    return nil, "The drop does not identify an absolute Ipe drawing path."
  end
  return { source = source, page = page, scale = scale, mode = mode }
end

local function finite_positive(value)
  return value == value and value > 0 and value < math.huge
end

local function selected_reference_dimensions(model)
  if not model.selection or not model.page or not model.vno then
    return nil, nil, "This Ipe version does not expose the current selection."
  end
  local selection = model:selection()
  if #selection == 0 then
    return nil, nil, "No Ipe reference object is selected. Select one visible object."
  elseif #selection > 1 then
    return nil, nil, "Multiple Ipe objects are selected. Select only one visible object."
  end
  local page = model:page()
  if not page or not page.visible or not page.bbox or
     not page.layerOf or not page.layerMatrices or not page.active then
    return nil, nil, "This Ipe version does not expose the reference geometry APIs."
  end
  local index = selection[1]
  if index < 1 or index > #page or not page:visible(model.vno, index) then
    return nil, nil, "The selected reference is not visible in the current view."
  end
  local bounds = page:bbox(index)
  if bounds:isEmpty() then
    return nil, nil, "The selected reference has no measurable bounds."
  end

  local layerMatrices = page:layerMatrices(model.vno)
  local layerMatrix = layerMatrices and layerMatrices[page:layerOf(index)]
  local activeMatrix = layerMatrices and layerMatrices[page:active(model.vno)]
  if layerMatrix or activeMatrix then
    return nil, nil, "Reference matching does not support view-transformed reference or active layers."
  end
  local referenceSize = bounds:topRight() - bounds:bottomLeft()
  if not finite_positive(referenceSize.x) or not finite_positive(referenceSize.y) then
    return nil, nil, "The selected reference has a zero or invalid dimension."
  end
  return referenceSize.x, referenceSize.y
end

local function reference_scale(model, source_bounds)
  local reference_width, reference_height, reason = selected_reference_dimensions(model)
  if not reference_width then
    return nil, reason
  end
  local source_size = source_bounds:topRight() - source_bounds:bottomLeft()
  if not finite_positive(source_size.x) or not finite_positive(source_size.y) then
    return nil, "The source drawing has a zero or invalid dimension."
  end
  local factor = math.min(reference_width / source_size.x, reference_height / source_size.y)
  if not finite_positive(factor) or factor < 0.01 or factor > 10 then
    return nil, "The calculated reference scale is outside the supported 1%-1000% range."
  end
  return factor
end

local function styles_differ(source, destination)
  local a, b = source:sheets(), destination:sheets()
  if a:count() ~= b:count() then return true end
  for i = 1, a:count() do
    if a:sheet(i):xml() ~= b:sheet(i):xml() then return true end
  end
  return source:properties().preamble ~= destination:properties().preamble
end

local function trim(value)
  return value:match("^%s*(.-)%s*$")
end

local function uncomment(line)
  for index = 1, #line do
    if line:sub(index, index) == "%" then
      local escapes, previous = 0, index - 1
      while previous > 0 and line:sub(previous, previous) == "\\" do
        escapes, previous = escapes + 1, previous - 1
      end
      if escapes % 2 == 0 then return line:sub(1, index - 1) end
    end
  end
  return line
end

local function includes(preamble)
  local entries, warnings = {}, {}
  local ambiguous = false
  for rawLine in (preamble .. "\n"):gmatch("(.-)\n") do
    local line = trim(uncomment(rawLine))
    for token in line:gmatch("\\([%a]+)") do
      if token:match("^if") or token == "unless" or token == "expandafter" or
         token == "csname" then
        ambiguous = true
      end
    end
    local command, rest = line:match("^\\([%a]+)%s*(.-)%s*$")
    if command == "usepackage" or command == "RequirePackage" or
       command == "input" or command == "include" then
      local options, names = rest:match("^%[([^%[%]]*)%]%s*{([^{}]*)}$")
      if not names then names = rest:match("^{([^{}]*)}$") end
      local isPackage = command == "usepackage" or command == "RequirePackage"
      if names and (isPackage or not options) then
        local parsed = {}
        for rawName in (names .. ","):gmatch("(.-),") do
          local name = trim(rawName)
          if name == "" or not name:match("^[%w_%.%+%-%/]+$") or
             (not isPackage and #parsed > 0) then
            parsed = nil
            break
          end
          parsed[#parsed + 1] = name
        end
        if parsed and #parsed > 0 then
          for _, name in ipairs(parsed) do
            entries[#entries + 1] = {
              key = (isPackage and "package:" or command .. ":") .. name,
              isPackage = isPackage,
              options = trim(options or ""),
              text = "\\" .. command ..
                (options and "[" .. options .. "]" or "") .. "{" .. name .. "}",
            }
          end
        else
          warnings[#warnings + 1] = line
          ambiguous = true
        end
      else
        warnings[#warnings + 1] = line
        ambiguous = true
      end
    elseif line ~= "" then
      ambiguous = true
    end
  end
  return entries, warnings, ambiguous
end

local function missing_includes(source, destination)
  local sourceEntries, unsupported, sourceAmbiguous = includes(source or "")
  local targetEntries, targetUnsupported, targetAmbiguous = includes(destination or "")
  local known, missing, warnings = {}, {}, {}
  for _, line in ipairs(unsupported) do warnings[#warnings + 1] = line end
  for _, line in ipairs(targetUnsupported) do warnings[#warnings + 1] = line end
  if sourceAmbiguous or targetAmbiguous then
    warnings[#warnings + 1] = "Complex, conditional or dynamic preamble: review includes manually."
    for _, entry in ipairs(sourceEntries) do warnings[#warnings + 1] = entry.text end
    return missing, warnings
  end
  local hasFileInclude = false
  for _, entry in ipairs(sourceEntries) do
    if not entry.isPackage then hasFileInclude = true end
  end
  for _, entry in ipairs(targetEntries) do
    if not entry.isPackage then hasFileInclude = true end
  end
  if hasFileInclude and not (#sourceEntries == 1 and not sourceEntries[1].isPackage and
                             #targetEntries == 0) then
    warnings[#warnings + 1] = "File includes may affect other commands: review them manually."
    for _, entry in ipairs(sourceEntries) do warnings[#warnings + 1] = entry.text end
    return missing, warnings
  end
  local targetOrder = {}
  for index, entry in ipairs(targetEntries) do
    known[entry.key] = entry.options
    if not targetOrder[entry.key] then targetOrder[entry.key] = index end
  end
  local lastIndex, missingBeforeExisting, orderConflict = 0, false, false
  for _, entry in ipairs(sourceEntries) do
    local index = targetOrder[entry.key]
    if index then
      if missingBeforeExisting or index < lastIndex then orderConflict = true end
      lastIndex = index
    else
      missingBeforeExisting = true
    end
    local existing = known[entry.key]
    if existing == nil then
      missing[#missing + 1] = entry.text
      known[entry.key] = entry.options
    elseif existing ~= entry.options then
      warnings[#warnings + 1] = entry.text .. " (different package options)"
    end
  end
  if orderConflict and #missing > 0 then
    warnings[#warnings + 1] = "Package load order may change: review the includes manually."
    for _, line in ipairs(missing) do warnings[#warnings + 1] = line end
    return {}, warnings
  end
  return missing, warnings
end

local function start_paste_with_includes(model, objects, center, additions, originalPreamble)
  local destination = model.doc
  local tool = _G.PASTETOOL:new(model, objects, center)
  if #additions == 0 then return end
  local mouseButton = tool.mouseButton
  function tool:mouseButton(button, modifiers, press)
    if model.doc ~= destination or
       (model.doc:properties().preamble or "") ~= originalPreamble then
      model.ui:finishTool()
      model:warning("Document changed during placement",
        "The LaTeX preamble changed. Drop the drawing again to review the includes.")
      return
    end
    local previousRegister = _G.rawget(model, "register")
    local register = model.register
    model.register = function(self, transaction)
      local original = self.doc:properties()
      local updated = self.doc:properties()
      local separator = (originalPreamble == "" or originalPreamble:sub(-1) == "\n") and "" or "\n"
      updated.preamble = originalPreamble .. separator .. table.concat(additions, "\n") .. "\n"
      local undo, redo = transaction.undo, transaction.redo
      transaction.undo = function(t, doc)
        undo(t, doc)
        doc:setProperties(original)
      end
      transaction.redo = function(t, doc)
        doc:setProperties(updated)
        redo(t, doc)
      end
      return register(self, transaction)
    end
    local ok, err = _G.pcall(mouseButton, self, button, modifiers, press)
    _G.rawset(model, "register", previousRegister)
    if not ok then _G.error(err) end
  end
end

local function start_placement(model, path)
  local packet, err = read_packet(path)
  if not packet then
    model:warning("Cannot read the library drop", err)
    return
  end
  local doc, message = ipe.Document(packet.source)
  if not doc then
    model:warning("Cannot open this as an editable Ipe drawing", message)
    return
  end
  if packet.page > #doc then
    model:warning("Page does not exist", "This drawing has " .. #doc .. " page(s).")
    return
  end
  local page = doc[packet.page]
  local objects, bounds = {}, ipe.Rect()
  for index, object in page:objects() do
    if page:visible(1, index) then
      objects[#objects + 1] = object:clone()
      bounds:add(page:bbox(index))
    end
  end
  if #objects == 0 or bounds:isEmpty() then
    model:warning("No visible objects on this page")
    return
  end
  local originalPreamble = model.doc:properties().preamble or ""
  local additions, includeWarnings = missing_includes(
    doc:properties().preamble or "", originalPreamble)
  if styles_differ(doc, model.doc) or #additions > 0 or #includeWarnings > 0 then
    local detail = "Objects use the current document's styles after placement. " ..
      "Their appearance or text may change."
    if #additions > 0 then
      detail = detail .. "\n\nAfter placement, add these LaTeX includes to the document:\n" ..
        table.concat(additions, "\n") ..
        "\n\nThese commands can load packages or files when LaTeX runs."
    end
    if #includeWarnings > 0 then
      detail = detail .. "\n\nReview these unsupported or conflicting includes manually:\n" ..
        table.concat(includeWarnings, "\n")
    end
    local answer = ipeui.messageBox(model.ui:win(), "question",
      "The drawing uses different styles or a different LaTeX preamble.",
      detail .. "\n\nContinue?", "yesnocancel")
    if answer ~= 1 then return end
  end
  local center = (bounds:bottomLeft() + bounds:topRight()) * 0.5
  local factor = packet.scale / 100
  if packet.mode == "fit-reference" then
    local ok, referenceFactor, reason = _G.pcall(reference_scale, model, bounds)
    if not ok then
      reason = "Could not inspect the selected Ipe reference: " .. tostring(referenceFactor)
      referenceFactor = nil
    end
    if referenceFactor then
      factor = referenceFactor
    else
      model:warning("Reference scale unavailable",
        reason .. " Using the manual scale of " .. packet.scale .. "%.")
    end
  end
  local matrix = ipe.Matrix(factor, 0, 0, factor, 0, 0)
  for _, object in ipairs(objects) do
    object:setMatrix(matrix * object:matrix())
  end
  start_paste_with_includes(model, objects, center * factor, additions, originalPreamble)
  model.ui:explain("Move the mouse and click to place the library drawing; Escape cancels")
end

local state = _G.IpeLibraryDropBridge
if not state then
  state = { original = _G.MODEL.insert_image }
  _G.IpeLibraryDropBridge = state
end
_G.MODEL.insert_image = function(model, path)
  if packet_path(path) then
    return start_placement(model, path)
  end
  return state.original(model, path)
end

-- Ctrl+V (paste_at_cursor) and Edit > Paste read a copied library packet as a file path.
state.paste = state.paste or {}
for _, name in ipairs({ "action_paste_at_cursor", "action_paste" }) do
  local original = state.paste[name] or _G.MODEL[name]
  if original then
    state.paste[name] = original
    _G.MODEL[name] = function(model, ...)
      local format, value = model:clipboard(true)
      if format == "path" and packet_path(value) then
        return start_placement(model, value)
      end
      return original(model, ...)
    end
  end
end

function run(model)
  if drop_root then
    model.ui:explain("Ipe library drop bridge is active (reference matching v3, clipboard paste)")
  else
    model:warning("Ipe library drop bridge is unavailable", "LOCALAPPDATA is not set.")
  end
end
